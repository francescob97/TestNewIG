// =============================================================================
//  GeoHlaFederate.h -- La sorgente HLA: un federato su un thread suo.
//  STRATO: UNREAL (+ l'RTI, se c'e': WITH_GEOWORLD_HLA).
//
//  Il thread si collega all'RTI, entra nella federazione (la crea se non
//  c'e'), si abbona agli oggetti dell'RPR-FOM (PhysicalEntity, Platform) e
//  alle interazioni WeaponFire e MunitionDetonation, e poi chiede le
//  chiamate dell'RTI (il modello "evocato": le chiamate arrivano SOLO quando
//  il federato le chiede, sul suo thread, cosi' non serve un lucchetto). Le
//  maniglie diventano nomi e i valori passano a Hla::FRprTranslator, che
//  produce gli FEntityUpdate per la coda di tutte le sorgenti.
//
//  Pubblicare (la camera): il game thread mette i valori da mandare in una
//  coda; il thread del federato registra l'oggetto la prima volta e poi li
//  manda (l'ambasciatore dell'RTI si usa da un thread solo).
//
//  Senza RTI (WITH_GEOWORLD_HLA=0) la sorgente esiste ma non si apre: dice
//  che cosa manca.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Containers/Queue.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Sources/GeoEntitySource.h"

#include "Hla/RprFom.h"

#include <atomic>
#include <string>
#include <vector>

/** Dove e come entrare. */
struct FGeoHlaConfig
{
	FString Federation = TEXT("GeoWorld");
	/** I moduli del FOM (i file .xml dell'RPR-FOM 2.0); vuoto: quelli che la federazione ha gia'. */
	TArray<FString> FomModules;
	/** Il "local settings designator" dell'RTI: "crcAddress=host:8989" (Pitch), "rti://host" (OpenRTI); vuoto quello di serie. */
	FString Connect;
	FString FederateName = TEXT("GeoWorld-IG");
};

/** Fra il thread del federato e UGeoHlaSubsystem (il game thread). */
class FGeoHlaLink
{
public:
	explicit FGeoHlaLink(const FGeoHlaConfig& InConfig) : Config(InConfig) {}

	const FGeoHlaConfig& GetConfig() const { return Config; }

	TQueue<GeoWorld::Dis::FFireEvent, EQueueMode::Spsc> Fires;
	TQueue<GeoWorld::Dis::FDetonationEvent, EQueueMode::Spsc> Detonations;
	/** Gli attributi della nostra entita' da mandare (dal game thread al federato). */
	TQueue<GeoWorld::Hla::FValues, EQueueMode::Spsc> ToPublish;
	/** Il nome dell'oggetto pubblicato (vuoto: non pubblicato ancora). */
	std::atomic<bool> bJoined{ false };
	std::atomic<uint64> Published{ 0 };

	void SetSummary(const FString& Text);
	FString GetSummary() const;

private:
	const FGeoHlaConfig Config;
	mutable FCriticalSection Lock;
	FString Summary;
};

class FGeoHlaSource final : public IGeoEntitySource, public FRunnable
{
public:
	FGeoHlaSource(uint32 InSourceId, const TSharedRef<FGeoHlaLink, ESPMode::ThreadSafe>& InLink);
	virtual ~FGeoHlaSource() override;

	/** Il modulo e' stato compilato con un RTI. */
	static bool IsAvailable();

	// IGeoEntitySource
	virtual uint32 GetSourceId() const override { return SourceId; }
	virtual FString GetName() const override;
	virtual FString GetAddress() const override;
	virtual bool Open(const TSharedRef<FGeoEntityQueue, ESPMode::ThreadSafe>& InQueue, FString& OutError) override;
	virtual void Close() override;
	virtual FGeoEntitySourceStatus GetStatus() const override;

	// FRunnable
	virtual uint32 Run() override;
	virtual void Stop() override { bStopping.store(true); }

	/** Per il codice dell'RTI (GeoHlaFederate.cpp). */
	void SetState(EGeoSourceState State, const FString& Message);
	void Deliver(GeoWorld::Hla::FRprTranslator::FOutput& Out);
	bool IsStopping() const { return bStopping.load(); }
	FGeoHlaLink& GetLink() { return *Link; }
	uint32 GetSourceNumber() const { return SourceId; }

private:
	const uint32 SourceId;
	TSharedRef<FGeoHlaLink, ESPMode::ThreadSafe> Link;
	TSharedPtr<FGeoEntityQueue, ESPMode::ThreadSafe> Queue;
	FRunnableThread* Thread = nullptr;
	std::atomic<bool> bStopping{ false };

	mutable FCriticalSection StatusLock;
	FGeoEntitySourceStatus Status;
};
