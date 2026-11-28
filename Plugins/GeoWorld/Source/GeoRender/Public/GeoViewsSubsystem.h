// =============================================================================
//  GeoViewsSubsystem.h -- Piu' viste, piu' finestre. STRATO: UNREAL.
//
//  Ogni vista in piu' e' una SceneCapture2D che disegna in una texture, e la
//  texture si mostra in una finestra sua (o in un widget, o in niente: la
//  texture si puo' prendere con GetViewTexture). Tre modi di stare al mondo:
//
//   - Occhio: la vista segue la camera attiva, girata come il canale (i
//     canali laterali di un simulatore, lo specchietto). Stessa posa della
//     vista principale in ogni frame: i bordi dei canali combaciano;
//   - Mondo: la posa la dice qualcun altro a ogni frame (CIGI: una vista
//     attaccata a un'entita'; un Blueprint);
//   - Geo: un punto fisso sulla Terra (latitudine, longitudine, quota) con
//     rotta, beccheggio e rollio rispetto al nord e all'orizzonte del posto.
//
//  Il frustum puo' essere fuori asse (i canali di un cupolino, le viste di
//  CIGI View Definition): la proiezione e' la matrice di Views/ViewChannels.h.
//  Lo specchio si fa girando l'immagine, non la proiezione.
//
//  E il TERRENO: le viste in piu' entrano nella selezione delle tile
//  (UGeoQuadtreeSubsystem::SetExtraViewsProvider), cosi' un canale laterale
//  non vede tile grossolane e una vista lontana non vede il vuoto.
//
//  docs/viste-design.md spiega le scelte; docs/manuale/25-viste.md come si usa.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "Views/ViewChannels.h"

#include <vector>

#include "GeoViewsSubsystem.generated.h"

class SImage;
class SWindow;
struct FGeoreferenceSnapshot;
class UGeoQuadtreeSubsystem;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
struct FSlateBrush;

/** Dove sta una vista. */
UENUM(BlueprintType)
enum class EGeoViewMount : uint8
{
	/** Segue la camera attiva, girata come il canale. */
	Occhio,
	/** La posa la dice qualcuno a ogni frame (SetViewWorldPose). */
	Mondo,
	/** Un punto fisso sulla Terra (SetViewGeoPose). */
	Geo,
};

/** Una vista e quello che le serve per esistere. */
USTRUCT()
struct FGeoViewSlot
{
	GENERATED_BODY()

	UPROPERTY() FName Name;
	UPROPERTY() TObjectPtr<USceneCaptureComponent2D> Capture;
	UPROPERTY() TObjectPtr<UTextureRenderTarget2D> Target;

	/** La rotazione rispetto all'occhio, il frustum, i pixel, lo specchio (strato puro). */
	GeoWorld::Views::FChannel Channel;
	/** Anche dall'alto in basso (CIGI View Definition, specchio verticale). */
	bool bMirrorVertical = false;

	EGeoViewMount Mount = EGeoViewMount::Occhio;
	/** Modo Mondo: l'ultima posa ricevuta (coordinate Unreal di quel frame) e quando. */
	FVector WorldLocation = FVector::ZeroVector;
	FQuat WorldRotation = FQuat::Identity;
	bool bHasWorldPose = false;
	/** Modo Geo: gradi, metri sull'ellissoide; rotta da nord, beccheggio in su, rollio a destra. */
	double GeoLatDeg = 0.0, GeoLonDeg = 0.0, GeoHeightM = 0.0, GeoHeadingDeg = 0.0, GeoPitchDeg = 0.0, GeoRollDeg = 0.0;

	/** La vista entra nella scelta delle tile del terreno. */
	bool bAffectsLod = true;
	/** Chi la governa ("" = l'utente; "CIGI" = il subsystem di CIGI, che la rifa' e la toglie). */
	FString Owner;

	/** La posa usata in questo frame (anche per la selezione delle tile). */
	FVector CurrentLocation = FVector::ZeroVector;
	FQuat CurrentRotation = FQuat::Identity;
	bool bHasCurrentPose = false;
	/** Ferma: la finestra l'ha chiusa l'utente (non cattura, non chiede tile; geo.Views.Window la riapre). */
	bool bPaused = false;

	TSharedPtr<FSlateBrush> Brush;
	TSharedPtr<SWindow> Window;
	TSharedPtr<SImage> Image;
};

UCLASS()
class GEORENDER_API UGeoViewsSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	// --- Creare e togliere ---------------------------------------------------

	/**
	 * Una vista nuova (o la stessa rifatta, se il nome c'e' gia'). bWindow:
	 * si apre una finestra sua; altrimenti la texture e basta.
	 */
	bool AddView(FName Name, const GeoWorld::Views::FChannel& Channel, EGeoViewMount Mount, bool bWindow, const FString& Owner = FString());
	bool RemoveView(FName Name);
	/** Toglie tutte le viste di un proprietario ("" = quelle dell'utente); Owner nullo: tutte. */
	int32 RemoveViews(const FString* Owner);
	bool HasView(FName Name) const { return Find(Name) != nullptr; }
	int32 GetViewCount() const { return Slots.Num(); }
	/** I nomi delle viste di un proprietario ("" = quelle dell'utente). */
	TArray<FName> GetViewNames(const FString& Owner) const;
	/** Al massimo tante viste: ognuna ridisegna la scena intera. */
	static constexpr int32 MaxViews = 16;

	/** Canali affiancati (tre da 60 gradi...), chiamati "canale 1", "canale 2"... Ritorna quanti. */
	int32 AddSideBySide(int32 Count, double TotalHorizontalDeg, double VerticalDeg, int32 Width, int32 Height);

	// --- Blueprint -----------------------------------------------------------

	/** Una vista che segue la camera, girata (gradi) e con un campo orizzontale simmetrico. */
	UFUNCTION(BlueprintCallable, Category = "GeoWorld|Viste")
	bool AddEyeView(FName Name, float YawDeg, float PitchDeg, float RollDeg, float HorizontalFovDeg, int32 Width = 1280, int32 Height = 720, bool bMirrorImage = false, bool bWindow = true);

	UFUNCTION(BlueprintCallable, Category = "GeoWorld|Viste")
	bool RemoveViewByName(FName Name) { return RemoveView(Name); }

	/** La texture della vista (per un widget, un materiale): nulla se la vista non c'e'. */
	UFUNCTION(BlueprintCallable, Category = "GeoWorld|Viste")
	UTextureRenderTarget2D* GetViewTexture(FName Name) const;

	/** Modo Mondo: la posa di questo frame, in coordinate Unreal. */
	UFUNCTION(BlueprintCallable, Category = "GeoWorld|Viste")
	bool SetViewPose(FName Name, const FVector& Location, const FRotator& Rotation) { return SetViewWorldPose(Name, Location, Rotation.Quaternion()); }

	// --- Cambiare una vista --------------------------------------------------

	bool SetViewWorldPose(FName Name, const FVector& Location, const FQuat& Rotation);
	/** Modo Geo: un punto fisso e l'assetto rispetto al nord e all'orizzonte locali. */
	bool SetViewGeoPose(FName Name, double LatDeg, double LonDeg, double HeightM, double HeadingDeg, double PitchDeg, double RollDeg);
	/** Torna a seguire la camera. */
	bool SetViewEye(FName Name);
	/** Il canale (rotazione, frustum, pixel, specchio): la texture si rifa' se cambiano i pixel. */
	bool SetViewChannel(FName Name, const GeoWorld::Views::FChannel& Channel);
	bool SetViewMirror(FName Name, bool bHorizontal, bool bVertical);
	/** Apre o sposta la finestra: posizione e misura in pixel dello schermo; bBorderless senza bordi (un proiettore). */
	bool SetViewWindow(FName Name, int32 X, int32 Y, int32 Width, int32 Height, bool bBorderless);
	bool CloseViewWindow(FName Name);
	bool SetViewAffectsLod(FName Name, bool bAffects);

	/** Le viste in piu' entrano nella scelta delle tile (di serie si'). */
	void SetLodEnabled(bool bInEnabled) { bLodEnabled = bInEnabled; }
	bool IsLodEnabled() const { return bLodEnabled; }

	/**
	 * L'esposizione di tutte le viste: un EV100 fisso (le auto-esposizioni di
	 * canali diversi vedono cose diverse, e ai bordi la luce salta), o
	 * automatica (bAuto). Vale anche per le viste create dopo.
	 */
	void SetExposure(bool bAuto, double Ev100);
	bool IsExposureAuto() const { return bExposureAuto; }
	double GetExposureEv100() const { return ExposureEv100; }

	/** Per geo.Views.List: una riga per vista. */
	TArray<FString> DescribeViews() const;

private:
	FGeoViewSlot* Find(FName Name);
	const FGeoViewSlot* Find(FName Name) const;
	bool EnsureRig();
	void ConfigureCapture(FGeoViewSlot& Slot);
	void ApplyProjection(FGeoViewSlot& Slot) const;
	void ApplyExposureTo(FGeoViewSlot& Slot) const;
	void ApplyMirror(FGeoViewSlot& Slot) const;
	void OpenWindow(FGeoViewSlot& Slot, const FVector2D* Position, const FVector2D* Size, bool bBorderless);
	void CloseWindowOf(FGeoViewSlot& Slot);
	void OnWindowClosedByUser(FName Name);
	void DestroySlot(FGeoViewSlot& Slot);
	bool UpdatePose(FGeoViewSlot& Slot, bool bHaveEye, const FVector& EyeLocation, const FQuat& EyeRotation, const FGeoreferenceSnapshot* Snapshot);
	void AppendSelectionViews(const GeoWorld::Quadtree::FViewParameters& Main, std::vector<GeoWorld::Quadtree::FViewParameters>& InOutViews) const;

	UPROPERTY(Transient)
	TArray<FGeoViewSlot> Slots;

	/** L'attore che porta le SceneCapture (invisibile, a parte). */
	UPROPERTY(Transient)
	TObjectPtr<AActor> Rig;

	TWeakObjectPtr<UGeoQuadtreeSubsystem> LodSubsystem;
	FDelegateHandle HudHandle;

	bool bLodEnabled = true;
	bool bExposureAuto = true;
	double ExposureEv100 = 12.0;
	/** Il piano vicino delle viste, unita' Unreal (come quello di serie del motore). */
	double NearClipUu = 10.0;
};
