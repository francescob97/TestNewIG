// =============================================================================
//  GeoEntitySubsystem.h -- Le entita' che arrivano da fuori, disegnate.
//  STRATO: UNREAL (Fase 7).
//
//      sorgenti (thread)  ->  coda MPSC  ->  registro  ->  attori
//
//  A OGNI FRAME, sul game thread:
//    1. si vuota la coda nel registro (Entities/EntityRegistry.h): gli
//       aggiornamenti sono gia' tradotti nella forma canonica dalle sorgenti;
//    2. ogni mezzo secondo se ne vanno quelle che tacciono da troppo;
//    3. ogni quarto di secondo si decide CHI ha un attore: le piu' vicine
//       alla camera entro il raggio, al massimo MaxActors. Il registro ha
//       tutte le entita', gli attori solo quelle che si vedono (sezione 11);
//    4. agli attori si da' la posa di adesso: estrapolata, con il rientro
//       morbido, dall'ECEF allo spazio di Unreal con l'origine di ADESSO.
//       Nessuna posizione Unreal si conserva: il rebase non tocca niente
//       (sezione 10), come per le tile.
//
//  IL SUOLO. Chi chiede di stare appoggiato al terreno (le auto, CIGI) sta
//  sul terreno DISEGNATO (UGeoPositionHudSubsystem::GroundHeightAt); se la
//  tile non c'e' ancora, con l'ultima quota nota, e si corregge quando
//  arriva (sezione 10: meglio approssimato subito che esatto fra tre frame).
//
//  LE QUOTE SUL LIVELLO DEL MARE si alzano dell'ondulazione del geoide: dal
//  dataset dell'acqua se c'e', altrimenti i 48 m dell'Italia (e lo si dice).
//
//  GLI ATTORI. Per ora forme fatte di scatole (il cubo del motore, colorato
//  per fazione) o un asset dalla tabella dei modelli. Chi non ha una regola
//  nella tabella prende la forma del suo dominio e il nome dice "?" e il
//  tipo: si vede che e' un ripiego.
//
//  I NOMI non sono testo nella scena (UTextRenderComponent e' una mesh: di
//  taglio non si legge, da lontano e' un puntino) ma scritte sul Canvas del
//  viewport, come il riquadro della posizione (UDebugDrawService): sempre
//  dritte verso la camera, sempre della stessa grandezza, anche
//  nell'editor senza Play.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/StrongObjectPtr.h"

#include "Entities/EntityModels.h"
#include "Entities/EntityRegistry.h"
#include "Models/ModelRig.h"
#include "Models/Collision.h"
#include "Models/Damage.h"
#include "Models/Effects.h"
#include "Models/RigDrive.h"
#include "Models/Thermal.h"
#include "Models/Visibility.h"
#include "Sources/GeoEntitySource.h"

#include "GeoEntitySubsystem.generated.h"

class AActor;
class APlayerController;
class FGeoModelLibrary;
class UCanvas;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USceneComponent;
class USpotLightComponent;
class UStaticMeshComponent;
class UStaticMesh;
struct FGeoLoadedModel;

/**
 * Due entita' che cominciano a toccarsi, o un'entita' nel terreno (B =
 * "terreno"): dove (nel mondo di Unreal), a che velocita' lungo la normale,
 * con che energia. Per i Blueprint (un suono, un effetto, il danno).
 */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FiveParams(FGeoEntityCollisionSignature, const FString&, EntityA, const FString&, EntityB, FVector, WorldLocation,
	float, RelativeSpeedMs, float, EnergyJ);

USTRUCT()
struct FGeoEntityStats
{
	GENERATED_BODY()

	/** Nel registro, con un attore, con la forma di ripiego. */
	UPROPERTY() int32 Entita = 0;
	UPROPERTY() int32 Attori = 0;
	UPROPERTY() int32 Ripieghi = 0;
	/** Aggiornamenti applicati, e al secondo (media sull'ultimo secondo). */
	UPROPERTY() int64 Aggiornamenti = 0;
	UPROPERTY() float AggiornamentiAlSecondo = 0.0f;
	/** Arrivati in disordine (scartati), rientri saltati (errore oltre i 100 m). */
	UPROPERTY() int64 InRitardo = 0;
	UPROPERTY() int64 Salti = 0;
	/** Le quote sul mare corrette con i 48 m di ripiego (manca il geoide). */
	UPROPERTY() bool bGeoideDiRipiego = false;
};

UCLASS()
class GEOENTITIES_API UGeoEntitySubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	using FEntityKey = GeoWorld::Entities::FEntityKey;

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableInEditor() const override { return true; }

	// --- Sorgenti ----------------------------------------------------------

	/** In ascolto della memoria condivisa con questo nome (geo.Entities.Listen). */
	bool ListenSharedMemory(const FString& MemoryName, FString& OutError);
	/** Ferma tutte le sorgenti e toglie tutte le entita'. */
	void StopAll();
	bool IsListening() const { return Sources.Num() > 0; }
	/** Una riga per sorgente: nome, stato, quante entita'. */
	TArray<FString> DescribeSources() const;
	/** Un numero nuovo per una sorgente fatta da fuori (CIGI, DIS): va nella chiave delle sue entita'. */
	uint32 ReserveSourceId() { return NextSourceId++; }
	/** Apre una sorgente fatta da fuori e la tiene con le altre (si ferma con StopAll o RemoveSource). */
	bool AddSource(TUniquePtr<IGeoEntitySource> Source, FString& OutError);
	/** Ferma una sorgente e toglie le sue entita'. False se non c'era. */
	bool RemoveSource(uint32 SourceId);
	bool HasSource(uint32 SourceId) const;

	// --- Manopole ----------------------------------------------------------

	void SetBlendSeconds(double InSeconds);
	double GetBlendSeconds() const { return Registry.Settings.BlendSeconds; }
	void SetTimeoutSeconds(double InSeconds) { TimeoutSeconds = FMath::Clamp(InSeconds, 0.5, 600.0); }
	double GetTimeoutSeconds() const { return TimeoutSeconds; }
	void SetActorRadiusM(double InRadiusM) { ActorRadiusM = FMath::Clamp(InRadiusM, 100.0, 500000.0); NextSelection = 0.0; }
	double GetActorRadiusM() const { return ActorRadiusM; }
	void SetMaxActors(int32 InCount) { MaxActors = FMath::Clamp(InCount, 1, 10000); NextSelection = 0.0; }
	int32 GetMaxActors() const { return MaxActors; }
	void SetLabelsEnabled(bool bInLabels);
	bool AreLabelsEnabled() const { return bLabels; }
	void SetDebugOverlayEnabled(bool bInShow) { bShowDebugOverlay = bInShow; }
	bool IsDebugOverlayEnabled() const { return bShowDebugOverlay; }

	// --- Modelli -----------------------------------------------------------

	/** Legge la tabella dei modelli (vuoto: quella di serie). Gli attori si rifanno. Errors: una riga per errore. */
	bool LoadModelTable(const FString& Path, TArray<FString>& OutErrors);
	const GeoWorld::Entities::FModelTable& GetModelTable() const { return Models; }
	const FString& GetModelTablePath() const { return ModelTablePath; }
	/** Gli asset della tabella che non si caricano. */
	const TArray<FString>& GetMissingAssets() const { return MissingAssets; }

	// --- Modelli da file (docs/modelli-design.md) --------------------------

	/** La cartella dei modelli (geo.Entities.ModelFolder): i modelli gia' letti si rileggono. */
	void SetModelFolder(const FString& Folder);
	FString GetModelFolder() const;
	/** Rilegge tutti i modelli da file (dopo averli cambiati sul disco). */
	void ReloadModels();
	/** Una riga per modello da file: pronto, in lettura, errore; parti, triangoli, texture mancanti. */
	TArray<FString> DescribeFileModels() const;
	/** Legge un modello adesso (sul game thread) e lo descrive: per geo.Entities.ModelInfo. */
	bool InspectModelFile(const FString& File, TArray<FString>& OutLines) const;
	/** Le parti mobili e gli switch del modello di un'entita' (per nome o numero). */
	bool DescribeEntityRig(const FString& Who, TArray<FString>& OutLines) const;
	/** Muove un DOF del modello di un'entita': rotazione (gradi: imbardata, beccheggio, rollio) e, se ci sono, traslazione (m). */
	bool SetEntityDof(const FString& Who, const FString& Dof, const TArray<double>& Values, FString& OutMessage);
	/** Sceglie la maschera di uno switch del modello di un'entita'. */
	bool SetEntitySwitch(const FString& Who, const FString& Switch, int32 Mask, FString& OutMessage);
	/**
	 * Fa girare un'animazione del file (glTF) sul modello di un'entita': per nome o
	 * numero; "stop" la ferma dov'e', "reset" torna alla posa di riposo.
	 */
	bool SetEntityAnimation(const FString& Who, const FString& Animation, bool bLoop, double Speed, FString& OutMessage);
	/**
	 * Un'articolazione data a mano (convenzione di DIS: gradi, imbardata a
	 * destra): "dis:4107" (tipo di parametro completo), "cigi:2", il nome di
	 * un'articolazione del descrittore, o il nome di una parte (allora i
	 * valori sono imbardata, beccheggio, rollio, x, y, z). "reset" toglie tutto.
	 */
	bool SetEntityArticulation(const FString& Who, const FString& What, const TArray<double>& Values, FString& OutMessage);
	/** Fa partire (o all'indietro, o ferma) una curva del descrittore. */
	bool PlayEntityCurve(const FString& Who, const FString& Curve, bool bReverse, bool bStop, double Speed, FString& OutMessage);
	/** Mette (o toglie, con un tipo vuoto) un carico su una stazione, come farebbe DIS. */
	bool SetEntityStore(const FString& Who, int32 Station, const FString& KindText, FString& OutMessage);
	/** Vuota se i materiali dei modelli ci sono. */
	FString GetModelMaterialProblem() const;

	// --- Collisioni e interrogazioni (docs/modelli-design.md, sezione 16) ----

	/** Il colpo di un'interrogazione: il terreno, o un'entita' con la sua parte. */
	struct FQueryHit
	{
		bool bTerrain = false;
		FEntityKey Entity;
		FString Label;
		FString PartName;
		GeoWorld::Core::FEcef Point;
		GeoWorld::Core::FEcef Normal;
		double DistanceM = 0.0;
	};

	/** La quota del terreno DISEGNATO (ellissoidica, m) in un punto. False se la tile non c'e'. */
	bool HeightOfTerrain(double LatDeg, double LonDeg, double& OutHeightM) const;
	/** Quanto un'entita' sta sopra il terreno disegnato (la sua radice), m. */
	bool HeightAboveTerrain(const FEntityKey& Key, double& OutM) const;
	/**
	 * Il primo colpo di un segmento (ECEF) contro il terreno e/o le forme delle
	 * entita' a schermo (tranne quelle in Ignore). La linea di vista e' "nessun colpo".
	 */
	bool TraceSegment(const GeoWorld::Core::FEcef& From, const GeoWorld::Core::FEcef& To, bool bTerrain, bool bEntities,
		const TArray<FEntityKey>& Ignore, FQueryHit& OutHit) const;
	/** Un punto per nome: un'entita' (il centro delle sue forme, o la radice) o "camera". */
	bool ResolvePoint(const FString& What, GeoWorld::Core::FEcef& OutPoint, TArray<FEntityKey>& OutKeys, FString& OutLabel) const;
	/** Le collisioni fra entita' (e con il terreno per aerei e munizioni): accese di serie. */
	void SetCollisionsEnabled(bool bInEnabled) { bCollisions = bInEnabled; }
	bool AreCollisionsEnabled() const { return bCollisions; }
	/** Le ultime collisioni, la piu' recente per prima. */
	TArray<FString> DescribeCollisions(int32 MaxLines) const;
	/** Le forme di collisione di un'entita' a schermo. */
	bool DescribeEntityShapes(const FString& Who, TArray<FString>& OutLines) const;
	/** Disegna le forme di collisione (linee di debug, un frame alla volta). */
	void SetShapesVisible(bool bInVisible) { bShowShapes = bInVisible; }
	bool AreShapesVisible() const { return bShowShapes; }

	UPROPERTY(BlueprintAssignable, Category = "GeoWorld|Entita")
	FGeoEntityCollisionSignature OnEntityCollision;

	// --- Luci, visibilita', assetto, effetti del moto (sezione 18) ----------

	/** Le luci delle entita' (navigazione, anticollisione, fari...): accese di serie. */
	void SetLightsEnabled(bool bInEnabled) { bEntityLights = bInEnabled; }
	bool AreLightsEnabled() const { return bEntityLights; }
	/** L'assetto sul terreno (quattro punti) e sulle onde (le navi): acceso di serie. */
	void SetAttitudeEnabled(bool bInEnabled) { bGroundAttitude = bInEnabled; }
	bool IsAttitudeEnabled() const { return bGroundAttitude; }
	/** Scarico, polvere, scie di condensazione, scie delle navi: accesi di serie. */
	void SetMotionEffectsEnabled(bool bInEnabled) { bMotionEffects = bInEnabled; }
	bool AreMotionEffectsEnabled() const { return bMotionEffects; }
	/** Le luci di un'entita' e quali sono accese adesso. */
	bool DescribeEntityLights(const FString& Who, TArray<FString>& OutLines) const;

	// --- Il danno (docs/modelli-design.md, sezione 17) -----------------------

	/** Il livello di danno di un'entita' a mano: 0 intatto .. 3 distrutto; -1 la ripara (reset). */
	bool SetEntityDamageLevel(const FString& Who, int32 Level, FString& OutMessage);
	/** Un colpo di EnergyJ su una parte (per nome; vuoto: la radice), come un urto. */
	bool HitEntity(const FString& Who, const FString& Part, double EnergyJ, FString& OutMessage);
	/** Il danno di un'entita': livello (nostro e del protocollo), salute delle parti, fumo, fuoco. */
	bool DescribeEntityDamage(const FString& Who, TArray<FString>& OutLines) const;

	// --- La termica (docs/modelli-design.md, sezione 15) ---------------------

	/** Le zone termiche di un'entita' (per nome o numero) con le loro temperature, per geo.Entities.Thermal. */
	bool DescribeEntityThermal(const FString& Who, TArray<FString>& OutLines) const;
	/** Il mondo che la termica usa adesso: sole, nuvole, aria al livello del mare, quante entita'. */
	TArray<FString> DescribeThermalEnvironment() const;
	/** Un'entita' (o tutte, con Who vuoto) allo stato stazionario di adesso: come se fosse cosi' da ore. */
	bool SoakEntityThermal(const FString& Who, FString& OutMessage);
	/** Il motore di un'entita' a mano, sopra il protocollo: 1 acceso, 0 spento, -1 torna al protocollo. */
	bool SetEntityEngine(const FString& Who, int32 State, FString& OutMessage);
	/** Il tempo della termica: 1 come l'orologio, 60 un minuto al secondo (per vedere un motore scaldarsi), 0 fermo. */
	void SetThermalSpeed(double InSpeed) { ThermalSpeed = FMath::Clamp(InSpeed, 0.0, 3600.0); }
	double GetThermalSpeed() const { return ThermalSpeed; }
	/** I falsi colori: ogni parte del colore della temperatura della sua zona, da MinC (nero) a MaxC (bianco). */
	void SetThermalView(bool bInEnabled, double MinC, double MaxC);
	bool IsThermalViewEnabled() const { return bThermalView; }
	/**
	 * Le zone di un'entita' con temperatura (K) ed emissivita': per i sensori.
	 * False se l'entita' non c'e' (o la termica non l'ha ancora vista).
	 */
	bool GetEntityThermal(const FEntityKey& Key, TArray<FString>& OutZones, TArray<double>& OutTemperatureK, TArray<double>& OutEmissivity) const;

	/** Dove e' disegnata un'entita' adesso, nel mondo (come il suo attore, anche se non ce l'ha). False se non c'e'. */
	bool GetEntityWorldPose(const FEntityKey& Key, FVector& OutLocation, FQuat& OutRotation);
	/** La posa in ECEF (corpo -> ECEF); la quota di chi e' appoggiato e' quella del terreno disegnato. */
	bool GetEntityPoseEcef(const FEntityKey& Key, GeoWorld::Core::FEcef& OutPosition, GeoWorld::Entities::FQuatD& OutOrientation) const;
	/** Il nome di un'entita' nel registro (il nominativo, il "marking"). False se non c'e'. */
	bool GetEntityLabel(const FEntityKey& Key, FString& OutLabel) const;
	/** L'ondulazione del geoide (m) in un punto: quella del dataset dell'acqua, o quella di ripiego. */
	double GetGeoidUndulation(double LatDeg, double LonDeg) { return UndulationAt(GeoWorld::Core::FGeodetic::FromDegrees(LatDeg, LonDeg, 0.0)); }

	// --- Seguire -----------------------------------------------------------

	/** Segue un'entita' (il nome, o il numero) con la camera del Play. False se non la trova. */
	bool Follow(const FString& What, FString& OutDescription);
	void StopFollowing() { bFollowing = false; }
	bool IsFollowing() const { return bFollowing; }
	/**
	 * La camera ATTACCATA a un'entita', come una vista di CIGI: lo spostamento
	 * negli assi del corpo (m: avanti, destra, giu'), gli angoli rispetto al
	 * corpo (gradi: imbardata a destra, beccheggio in su, rollio a destra) e il
	 * campo orizzontale (gradi; 0 non lo tocca). La mette questo subsystem
	 * nello stesso frame, e con lo stesso tempo, dell'attore: in cabina non
	 * trema. Sostituisce il Follow. bHideEntity: l'entita' non si disegna
	 * (la camera e' dentro di lei).
	 */
	void AttachCamera(const FEntityKey& Key, const FVector& OffsetBodyM, const FRotator& RelativeDeg, double HorizontalFovDeg, bool bHideEntity);
	void DetachCamera();
	bool IsCameraAttached() const { return bCameraAttached; }

	/**
	 * Dove sta e come guarda una vista attaccata a un'entita', con la formula
	 * di AttachCamera (scostamento negli assi del corpo, angoli rispetto al
	 * corpo), nella posizione disegnata adesso. Per le viste in piu' (le viste
	 * di CIGI diverse dalla camera: UGeoViewsSubsystem).
	 */
	bool GetEntityViewPose(const FEntityKey& Key, const FVector& OffsetBodyM, const FRotator& RelativeDeg, FVector& OutLocation, FQuat& OutRotation);

	// --- Diagnostica -------------------------------------------------------

	FGeoEntityStats GetStats() const { return Stats; }
	/** Una riga per entita' (le piu' vicine per prime), per geo.Entities.List. */
	TArray<FString> DescribeEntities(int32 MaxLines) const;
	/** Per il riquadro: "7, 5 a schermo; memoria condivisa: ricevo". Vuota se non c'e' niente. */
	FString DescribeForHud() const;
	/** Chi si segue, per il riquadro. Vuota se nessuno. */
	FString DescribeFollowed() const;

private:
	/** Quello che si vede di un'entita'. */
	struct FVisual
	{
		TWeakObjectPtr<AActor> Actor;
		/** Il nome da scrivere (rifatto a ogni scelta, ogni quarto di secondo). */
		FString LabelText;
		/** La forma di ripiego (nessuna regola della tabella). */
		bool bFallback = false;
		/** Il modello, come lo dice la tabella. */
		FString ModelText;
		double ExtentM = 3.0;
		/** L'ultima quota del suolo nota, per chi sta appoggiato (sezione 10). */
		double GroundM = 0.0;
		bool bHasGround = false;
		/** La generazione della tabella dei modelli con cui e' stato fatto l'attore. */
		uint32 ModelGeneration = 0;
		/** Il modello da file (se la regola ne nomina uno), condiviso con le altre entita'. */
		TSharedPtr<FGeoLoadedModel> FileModel;
		/** Si aspetta che il modello sia letto: intanto c'e' la forma di serie. */
		bool bWaitingModel = false;
		/** Un componente per parte del rig (vuoto senza modello da file). */
		TArray<TWeakObjectPtr<USceneComponent>> Parts;
		/** I DOF, le pose e gli switch di questa entita'. */
		GeoWorld::Models::FRigState RigState;
		/** L'animazione del file che gira (-1 nessuna): da quando, a che velocita', in loop o una volta. */
		int32 Animation = -1;
		double AnimationStart = 0.0;
		double AnimationSpeed = 1.0;
		bool bAnimationLoop = true;
		/** Quella che la regola fa girare sempre ('anim' nella tabella). */
		FString AutoAnimation;
		/** Chi muove le parti (protocolli, comandi, regole, curve, sequenze): Models/RigDrive.h. */
		GeoWorld::Models::FRigDrive Drive;
		/** Il componente "Modello" (scala 100: sotto, tutto in metri). */
		TWeakObjectPtr<USceneComponent> ModelRoot;
		/** I segmenti di ogni cavo del descrittore. */
		TArray<TArray<TWeakObjectPtr<UStaticMeshComponent>>> Cables;
		/** I carichi sulle stazioni: chi, che modello, i componenti fatti. */
		struct FStoreVisual
		{
			uint32 Station = 0;
			GeoWorld::Entities::FEntityKind Kind;
			int32 AttachPoint = -1;
			TSharedPtr<FGeoLoadedModel> FileModel;
			bool bBuilt = false;
			TWeakObjectPtr<USceneComponent> Root;
			TArray<TWeakObjectPtr<USceneComponent>> Components;
		};
		TArray<FStoreVisual> Stores;
		/** Il danno del modello (switch, parti da staccare, punti del fumo e del fuoco). */
		TSharedPtr<const GeoWorld::Models::FDamageModel, ESPMode::ThreadSafe> Damage;
		/** Il danno che si vede adesso: il livello e l'annerito messi, le parti gia' volate via. */
		int32 AppliedDamageLevel = 0;
		double AppliedChar = 0.0;
		bool bDetached = false;
		/** Le parti nascoste perche' sono volate via (ApplyRig non le riaccende). */
		TArray<int32> HiddenParts;
		/** I materiali anneriti messi sopra (componente, posto, materiale). */
		struct FCharMaterial
		{
			TWeakObjectPtr<UStaticMeshComponent> Component;
			int32 Slot = 0;
			TWeakObjectPtr<UMaterialInstanceDynamic> Material;
		};
		TArray<FCharMaterial> CharMaterials;
		/** Fumo e fuoco: un emettitore per punto, uno sbuffo per componente. */
		struct FEffectVisual
		{
			GeoWorld::Models::FPuffEmitter Emitter;
			int32 Point = 0;
			bool bFire = false;
			/** Per gli effetti del moto: 0 scarico, 1 polvere, 2 scia di condensazione, 3 scia della nave. */
			uint8 MotionKind = 0;
			TArray<TWeakObjectPtr<UStaticMeshComponent>> Components;
			TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> Materials;
		};
		TArray<FEffectVisual> Effects;
		TArray<FEffectVisual> MotionEffects;
		/** Il contenitore del modello nell'attore (avanti, destra, alto; metri): luci, effetti, assetto. */
		double BoundsMin[3] = { -1.0, -1.0, 0.0 };
		double BoundsMax[3] = { 1.0, 1.0, 1.0 };
		/** Le luci: il modello, un puntino per luce, un faro di Unreal per quelle che illuminano (quando e' vicino). */
		TSharedPtr<const GeoWorld::Models::FLightModel, ESPMode::ThreadSafe> Lights;
		TArray<TWeakObjectPtr<UStaticMeshComponent>> LightDots;
		TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> LightMaterials;
		TArray<TWeakObjectPtr<USpotLightComponent>> Spots;
		/** Il puntino da lontano (quando il modello e' piu' piccolo di pochi pixel). */
		TWeakObjectPtr<UStaticMeshComponent> FarDot;
		/** L'assetto sul terreno o sulle onde: beccheggio, rollio (gradi) e quota del piano, smussati. */
		double AttitudePitchDeg = 0.0;
		double AttitudeRollDeg = 0.0;
		double AttitudeHeightM = 0.0;
		double NextAttitude = 0.0;
		bool bHasAttitude = false;
		/** Le forme di collisione (del modello da file, o le scatole della tabella). */
		TSharedPtr<const GeoWorld::Models::FCollisionModel, ESPMode::ThreadSafe> Collision;
		/** La zona termica di ogni parte, e per quale modello termico e' stata calcolata. */
		TArray<int32> PartZones;
		const void* PartZonesModel = nullptr;
		/** I falsi colori: un materiale per zona, e se le parti li hanno adesso. */
		TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> ThermalMaterials;
		bool bThermalShown = false;
	};

	/** La termica di un'entita' (anche senza attore: un motore si scalda anche fuori vista). */
	struct FThermalTrack
	{
		TSharedPtr<const GeoWorld::Models::FThermalModel, ESPMode::ThreadSafe> Model;
		GeoWorld::Models::FThermalState State;
		/** Il mondo e l'entita' dell'ultimo passo (per i messaggi e per Soak). */
		GeoWorld::Models::FThermalEnvironment Environment;
		GeoWorld::Models::FThermalInputs Inputs;
		/** La grandezza nota del modello (le zone di serie scalano con lei). */
		double ExtentM = 0.0;
		double LastTime = 0.0;
	};

	struct FCandidate
	{
		FEntityKey Key;
		double DistanceM = 0.0;
	};

	void DrainQueue(double Now);
	void SelectActors(double Now);
	void UpdateActors(double Now);
	void UpdateFollow(double Now);
	void DrawDebug(double Now) const;
	/** I nomi, sul Canvas di ogni viewport di questo mondo (UDebugDrawService). */
	void DrawLabels(UCanvas* Canvas, APlayerController* Controller);

	/** La posa dell'entita' nello spazio di Unreal di adesso. False se non c'e' una georeferenziazione. */
	bool ComputeTransform(const GeoWorld::Entities::FEntityRecord& Record, FVisual* Visual, double Now,
		FVector& OutLocation, FQuat& OutRotation, GeoWorld::Core::FGeodetic& OutGeodetic) const;

	AActor* SpawnActorFor(const GeoWorld::Entities::FEntityRecord& Record, FVisual& Visual);
	/** Le parti di un modello da file sotto la radice dell'attore. */
	void BuildModelParts(AActor* Actor, USceneComponent* Root, const FGeoLoadedModel& Model, FVisual& Visual);
	/**
	 * Le trasformazioni delle parti mobili (DOF, animate) e, se c'e' la camera
	 * (nello spazio di Unreal), la visibilita' (switch, LOD).
	 */
	void ApplyRig(FVisual& Visual, const FVector* Camera) const;
	/** Un passo dell'animazione che gira: la posa di adesso; alla fine (senza loop) si ferma. False se non c'e' niente da fare. */
	bool AnimateVisual(FVisual& Visual, double Now) const;
	/** Le parti mosse da protocolli, comandi, regole, curve, sequenze; poi animazioni, cavi, carichi. */
	void DriveVisual(FVisual& Visual, const GeoWorld::Entities::FEntityRecord& Record, double Now);
	/** I cavi del descrittore (fatti una volta, poi spostati). */
	void BuildCables(AActor* Actor, FVisual& Visual);
	void UpdateCables(FVisual& Visual) const;
	/** I carichi: quelli che il record (o un comando) vuole, rispetto a quelli fatti. */
	void SyncStores(AActor* Actor, FVisual& Visual, const GeoWorld::Entities::FEntityRecord& Record);
	void UpdateStores(FVisual& Visual) const;
	/** Le luci di ogni entita' a schermo (accese, lampeggi, la dimensione minima in pixel, i fari vicini) e i puntini da lontano. */
	void UpdateLights(double Now);
	/** Scarico, polvere, scie: gli sbuffi del moto di un'entita'. */
	void UpdateMotionEffects(FVisual& Visual, const GeoWorld::Entities::FEntityRecord& Record, double Now, double DeltaSeconds);
	/** La sfera e il materiale degli sbuffi e delle luci (M_GeoEffect, o quello delle scatole). False se mancano. */
	bool EnsureEffectAssets();
	/** Le sfere di un emettitore (sotto l'attore, con la posizione nel mondo). */
	FVisual::FEffectVisual CreateEffectVisual(AActor* Actor, int32 Capacity, uint32 Seed);
	/** Un passo di un emettitore e le sue sfere in Unreal. True se ha sbuffi vivi. */
	bool StepEffectVisual(FVisual::FEffectVisual& Effect, const GeoWorld::Models::FPuffSettings& Settings, const double Source[3], const double Up[3],
		const double Wind[3], double DeltaSeconds, bool bEmit, double GlowScale);
	/** Il danno di ogni entita' a schermo, a ogni frame: switch, annerito, parti che volano via, fumo e fuoco; poi i detriti. */
	void UpdateDamage(double Now, double DeltaSeconds);
	/** Il danno che si vede di un'entita' adesso (il peggiore fra protocollo e nostro). */
	GeoWorld::Models::FDamageLook CurrentDamageLook(const GeoWorld::Entities::FEntityRecord& Record, double Now) const;
	/** Un urto (o un colpo a mano) su una parte di un'entita'. */
	void ApplyDamage(const FEntityKey& Key, int32 Part, double EnergyJ, double Now);
	void ApplyCharLook(FVisual& Visual, double Char, const GeoWorld::Entities::FEntityRecord& Record);
	void ClearCharLook(FVisual& Visual, const GeoWorld::Entities::FEntityRecord* Record);
	void UpdateEffects(FVisual& Visual, const GeoWorld::Entities::FEntityRecord& Record, const GeoWorld::Models::FDamageLook& Look, double Now, double DeltaSeconds);
	void SpawnDebris(const GeoWorld::Entities::FEntityRecord& Record, FVisual& Visual, double Now);
	void UpdateDebris(double DeltaSeconds);
	void DestroyAllDebris();
	/** Le forme di questo frame nel mondo, poi chi tocca chi (e il terreno), gli eventi, le linee di debug. */
	void UpdateCollisions(double Now);
	/** Dalla radice del modello (assi dell'attore, metri) all'ECEF, adesso (con il suolo per chi sta appoggiato). */
	bool RootToEcef(const GeoWorld::Entities::FEntityRecord& Record, const FVisual& Visual, double Now, GeoWorld::Models::FAffine& OutRootToWorld) const;
	/** La massa per l'energia degli urti: quella del descrittore, o quella di serie. */
	double MassOf(const GeoWorld::Entities::FEntityRecord& Record, const FVisual* Visual) const;
	void DrawShapes() const;
	/** Un passo della termica di tutte le entita' (una volta al secondo), poi i falsi colori. */
	void UpdateThermal(double Now);
	/** Il modello termico di un'entita': quello del descrittore del suo modello, o quello di serie del dominio. */
	TSharedPtr<const GeoWorld::Models::FThermalModel, ESPMode::ThreadSafe> ThermalModelFor(const GeoWorld::Entities::FEntityRecord& Record,
		const FVisual* Visual, double ExtentM);
	void ApplyThermalView(FVisual& Visual, const FThermalTrack& Track);
	void RestoreThermalView(FVisual& Visual, const GeoWorld::Entities::FEntityRecord* Record);
	/** Il motore acceso: il comando a mano se c'e', se no il protocollo (l'aspetto). */
	bool IsEngineOn(const GeoWorld::Entities::FEntityRecord& Record) const;
	/** Un'entita' del registro per nome (o numero), anche senza attore: la piu' vicina. */
	bool FindRecordKey(const FString& Who, FEntityKey& OutKey, FString& OutLabel) const;
	/**
	 * Il descrittore di un modello (articolazioni, regole, curve, attacchi, cavi, avvisi), per
	 * geo.Entities.Dof e geo.Entities.ModelInfo; con un'entita' (Visual) anche lo stato di adesso.
	 */
	static void DescribeDescriptor(const GeoWorld::Models::FModelRig& Rig, const GeoWorld::Models::FBoundDescriptor& Bound,
		const FString& Source, const FVisual* Visual, TArray<FString>& OutLines);
	/** L'entita' con questo nome (o numero) che ha un attore. */
	FVisual* FindVisual(const FString& Who, FString& OutLabel);
	const FVisual* FindVisual(const FString& Who, FString& OutLabel) const;
	void DestroyVisual(const FEntityKey& Key);
	void DestroyAllVisuals();
	UMaterialInterface* MaterialFor(GeoWorld::Entities::EForce Force, bool bFallback);
	FString LabelText(const GeoWorld::Entities::FEntityRecord& Record, const FVisual& Visual) const;
	double UndulationAt(const GeoWorld::Core::FGeodetic& Where);
	/** Un'entita' che se ne va: l'attore e tutto quello che si ricordava di lei. */
	void ForgetEntity(const FEntityKey& Key);
	void UpdateAttachedCamera(double Now);
	void ShowHiddenEntity();

	TSharedPtr<FGeoEntityQueue, ESPMode::ThreadSafe> Queue;
	TArray<TUniquePtr<IGeoEntitySource>> Sources;
	uint32 NextSourceId = 1;
	/** Le sorgenti tolte una per una: i loro aggiornamenti ancora in coda si scartano. */
	TSet<uint32> RemovedSources;

	GeoWorld::Entities::FEntityRegistry Registry;
	GeoWorld::Entities::FModelTable Models;
	FString ModelTablePath;
	TArray<FString> MissingAssets;
	uint32 ModelGeneration = 1;

	TMap<FEntityKey, FVisual> Visuals;
	/** La distanza di ogni entita' dalla camera all'ultima scelta (per List e il riquadro). */
	TMap<FEntityKey, double> Distances;

	TStrongObjectPtr<UStaticMesh> CubeMesh;
	/** Il cilindro del motore (100 unita' di diametro e di altezza): i segmenti dei cavi. */
	TStrongObjectPtr<UStaticMesh> CylinderMesh;
	TStrongObjectPtr<UMaterialInterface> BaseMaterial;
	/** Un materiale per fazione (0..3) e uno per i ripieghi (4). */
	TStrongObjectPtr<UMaterialInstanceDynamic> ForceMaterials[5];
	TMap<FString, TStrongObjectPtr<UStaticMesh>> AssetMeshes;
	/** I modelli da file (Private/ModelLibrary/GeoModelLibrary.h). */
	TSharedPtr<FGeoModelLibrary> Library;
	/** I problemi gia' detti nel registro (un'animazione della tabella che il modello non ha...): una volta sola. */
	TSet<FString> ReportedProblems;
	/** I carichi messi a mano (geo.Entities.Store), per entita': si aggiungono a quelli dei protocolli. */
	TMap<FEntityKey, TArray<GeoWorld::Entities::FAttachedStore>> CommandedStores;
	/** La camera dell'ultima scelta degli attori: la visibilita' delle sequenze fra una scelta e l'altra. */
	FVector LastCamera = FVector::ZeroVector;
	bool bHaveLastCamera = false;

	/** Le forme di ogni entita' a schermo in questo frame (ECEF), con la sfera che le contiene. */
	struct FEntityShapes
	{
		std::vector<GeoWorld::Models::FWorldShape> Shapes;
		double Center[3] = { 0.0, 0.0, 0.0 };
		double Radius = 0.0;
	};
	TMap<FEntityKey, FEntityShapes> WorldShapes;
	GeoWorld::Models::FContactTracker ContactTracker;
	bool bCollisions = true;
	bool bShowShapes = false;
	/** Le ultime collisioni (testo), e quante in tutto. */
	TArray<FString> RecentCollisions;
	int64 CollisionCount = 0;

	/** Il danno: per entita' (anche senza attore), i detriti che volano, gli sbuffi. */
	TMap<FEntityKey, GeoWorld::Models::FDamageState> DamageStates;
	struct FDebrisVisual
	{
		GeoWorld::Models::FDebris Physics;
		TWeakObjectPtr<UStaticMeshComponent> Component;
		/** La quota del suolo dove e' nato, per quando la tile sotto non c'e'. */
		double FallbackGroundM = 0.0;
		/** Da quanto esiste (s): dopo un po' se ne va. */
		double Life = 0.0;
	};
	TArray<FDebrisVisual> Debris;
	/** Le entita' i cui pezzi sono gia' volati via (un attore rifatto non li rilancia). */
	TSet<FEntityKey> DebrisSpawned;
	TWeakObjectPtr<AActor> DebrisActor;
	TStrongObjectPtr<UStaticMesh> SphereMesh;
	TStrongObjectPtr<UMaterialInterface> EffectMaterial;
	bool bEffectTranslucent = false;
	/** M7: le luci, l'assetto, gli effetti del moto; quanti fari di Unreal sono accesi. */
	bool bEntityLights = true;
	bool bGroundAttitude = true;
	bool bMotionEffects = true;
	int32 ActiveSpots = 0;
	double LastDamageTime = 0.0;

	/** La termica: per entita', i modelli di serie condivisi (per dominio e grandezza), i motori a mano. */
	TMap<FEntityKey, FThermalTrack> ThermalTracks;
	TMap<uint64, TSharedPtr<const GeoWorld::Models::FThermalModel, ESPMode::ThreadSafe>> DefaultThermalModels;
	TMap<FEntityKey, bool> CommandedEngine;
	double NextThermal = 0.0;
	double ThermalSpeed = 1.0;
	bool bThermalView = false;
	double ThermalViewMinC = -20.0;
	double ThermalViewMaxC = 120.0;
	/** Il materiale dei falsi colori: M_GeoEntity con la luce propria (o, se manca, BasicShapeMaterial). */
	TStrongObjectPtr<UMaterialInterface> ThermalMaterial;
	bool bThermalEmissive = false;

	double TimeoutSeconds = 5.0;
	double ActorRadiusM = 30000.0;
	int32 MaxActors = 400;
	bool bLabels = true;
	bool bShowDebugOverlay = false;

	bool bFollowing = false;
	FEntityKey FollowedKey;
	FString FollowedLabel;

	bool bCameraAttached = false;
	FEntityKey CameraKey;
	FVector CameraOffsetM = FVector::ZeroVector;
	FRotator CameraRelative = FRotator::ZeroRotator;
	double CameraFovDeg = 0.0;
	bool bCameraHidesEntity = false;
	/** L'entita' nascosta perche' la camera ci sta dentro (da rimostrare). */
	bool bEntityHidden = false;
	FEntityKey HiddenKey;

	FDelegateHandle GameDrawHandle;
	FDelegateHandle EditorDrawHandle;
	uint64 LastDrawnFrame = 0;
	const void* LastDrawnView = nullptr;

	double NextExpire = 0.0;
	double NextSelection = 0.0;
	double RateWindowStart = 0.0;
	int64 RateWindowCount = 0;
	FGeoEntityStats Stats;
};
