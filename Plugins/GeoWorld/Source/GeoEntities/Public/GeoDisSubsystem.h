// =============================================================================
//  GeoDisSubsystem.h -- GeoWorld in una rete DIS. STRATO: UNREAL.
//
//  geo.Dis.Listen apre la porta UDP (3000) e registra una sorgente presso
//  UGeoEntitySubsystem: le entita' degli altri simulatori arrivano come
//  quelle della memoria condivisa e di CIGI. Questo subsystem fa il resto:
//
//   - gli SPARI e le DETONAZIONI: un evento per i Blueprint (un suono, un
//     effetto, una camera che trema), un segno a schermo, l'elenco recente;
//   - la PUBBLICAZIONE (geo.Dis.Publish): la camera del Play diventa
//     un'entita' DIS (il suo id, il suo tipo, il suo nome), mandata quando
//     chi ascolta sbaglierebbe di piu' di 1 m o 3 gradi, o ogni 5 s.
//
//  docs/dis-design.md spiega le scelte; docs/manuale/23-dis.md come si usa.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "Dis/DisPublisher.h"

#include "GeoDisSubsystem.generated.h"

class FGeoDisLink;
class UGeoEntitySubsystem;

/** Uno sparo: dove (unita' Unreal), la velocita' del colpo (unita' Unreal al secondo), chi ha sparato, la munizione (il tipo di DIS). */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FGeoDisFireSignature, FVector, WorldLocation, FVector, Velocity, FString, Shooter, FString, Munition);
/** Una detonazione: dove, chi ha sparato, la munizione, l'esito (l'enumerazione di DIS: 1 sull'entita', 3 al suolo...). */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FGeoDisDetonationSignature, FVector, WorldLocation, FString, Shooter, FString, Munition, int32, Result);

UCLASS()
class GEOENTITIES_API UGeoDisSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableInEditor() const override { return true; }

	/** In ascolto sulla porta, di un'esercitazione (0: tutte); Address: dove si pubblica (broadcast, un indirizzo, un gruppo multicast). */
	bool Listen(int32 Port, int32 Exercise, const FString& Address, FString& OutError);
	void Stop();
	bool IsListening() const { return Link.IsValid(); }

	/** La camera del Play pubblicata come un'entita' DIS (servono Listen e il Play). */
	void SetPublishing(bool bInPublish);
	bool IsPublishing() const { return bPublish; }
	/** Chi siamo in rete: l'id, il tipo, il nome (11 caratteri), la fazione, l'algoritmo di estrapolazione. */
	void SetPublishedEntity(const GeoWorld::Dis::FEntityId& Id, const GeoWorld::Entities::FEntityKind& Kind, const FString& Marking);
	const GeoWorld::Dis::FPublisher::FSettings& GetPublishSettings() const { return Publisher.GetSettings(); }

	/** I timestamp delle PDU (falso: vale l'arrivo, per i simulatori che li mandano sbagliati). */
	void SetUseTimestamps(bool bInUse);
	bool UsesTimestamps() const { return bUseTimestamps; }
	/** I veicoli di terra e le persone si appoggiano al nostro terreno. */
	void SetClampGround(bool bInClamp);
	bool ClampsGround() const { return bClampGround; }
	/** Gli spari e le detonazioni si disegnano (una riga gialla, una sfera arancione). */
	void SetDrawEvents(bool bInDraw) { bDrawEvents = bInDraw; }
	bool DrawsEvents() const { return bDrawEvents; }

	UPROPERTY(BlueprintAssignable, Category = "GeoWorld|DIS")
	FGeoDisFireSignature OnFire;
	UPROPERTY(BlueprintAssignable, Category = "GeoWorld|DIS")
	FGeoDisDetonationSignature OnDetonation;

	/** Per geo.Dis.Status. */
	TArray<FString> Describe() const;
	/** Gli ultimi spari e detonazioni, il piu' recente per primo. */
	TArray<FString> DescribeEvents(int32 MaxLines) const;
	/** Per il riquadro: "12 entita', pubblico GEOWORLD". Vuota se non ascolta. */
	FString DescribeForHud() const;

private:
	void DrainEvents(UGeoEntitySubsystem& Entities);
	void Publish(double Now);
	FString LabelOf(const GeoWorld::Entities::FEntityKey& Key, UGeoEntitySubsystem& Entities) const;
	void Remember(const FString& Line);

	TSharedPtr<FGeoDisLink, ESPMode::ThreadSafe> Link;
	uint32 SourceId = 0;
	bool bUseTimestamps = true;
	bool bClampGround = true;
	bool bDrawEvents = true;

	bool bPublish = false;
	GeoWorld::Dis::FPublisher Publisher;
	GeoWorld::Dis::FMotionEstimator Motion;
	FString PublishProblem;

	uint64 FiresSeen = 0, DetonationsSeen = 0;
	TArray<FString> RecentEvents;
};
