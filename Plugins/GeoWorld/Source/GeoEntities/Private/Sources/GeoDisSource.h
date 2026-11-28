// =============================================================================
//  GeoDisSource.h -- La sorgente DIS: un socket UDP (broadcast o multicast) e
//  un thread che ascolta. STRATO: UNREAL.
//
//  Il thread riceve le PDU (Dis/DisPdu.h), le traduce (Dis/DisTranslator.h)
//  e mette le entita' nella coda del subsystem delle entita'; gli spari e le
//  detonazioni vanno in due code per UGeoDisSubsystem. Il traduttore lo
//  chiama anche quando non arriva niente (ogni 0,1 s): il battito e il
//  silenzio di 12 s dipendono dal tempo, non dalle PDU.
//
//  Lo stesso socket serve a PUBBLICARE (la camera, geo.Dis.Publish): il
//  subsystem manda dal game thread. Le nostre PDU tornano indietro (il
//  broadcast arriva anche a noi): il traduttore salta il nostro
//  sito:applicazione, che il subsystem gli dice con OwnSiteApplication.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Containers/Queue.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Sources/GeoEntitySource.h"

#include "Dis/DisTranslator.h"

#include <atomic>
#include <vector>

class FSocket;
class FInternetAddr;

/** Il socket, l'indirizzo, gli eventi: fra la sorgente (il suo thread) e UGeoDisSubsystem (il game thread). */
class FGeoDisLink
{
public:
	/** Address: il broadcast (255.255.255.255), un indirizzo, o un gruppo multicast (224-239.x.x.x, ci si unisce). */
	FGeoDisLink(int32 InPort, uint8 InExercise, const FString& InAddress) : Port(InPort), Exercise(InExercise), Address(InAddress) {}
	~FGeoDisLink();

	bool OpenSocket(FString& OutError);
	void CloseSocket();
	bool IsOpen() const;

	/** Il thread della sorgente: una PDU, aspettando al massimo WaitSeconds. */
	bool Receive(std::vector<uint8_t>& OutData, double WaitSeconds);
	/** Il game thread: all'indirizzo e alla porta (la pubblicazione). */
	bool Send(const std::vector<uint8_t>& Data);

	int32 GetPort() const { return Port; }
	uint8 GetExercise() const { return Exercise; }
	const FString& GetAddress() const { return Address; }
	bool IsMulticast() const { return bMulticast; }

	/** Il riassunto del traduttore (lo scrive il thread, lo legge geo.Dis.Status). */
	void SetSummary(const FString& Text);
	FString GetSummary() const;

	TQueue<GeoWorld::Dis::FFireEvent, EQueueMode::Spsc> Fires;
	TQueue<GeoWorld::Dis::FDetonationEvent, EQueueMode::Spsc> Detonations;
	/** Le nostre entita' (sito << 16 | applicazione): il traduttore le salta. 0: nessuna. */
	std::atomic<uint32> OwnSiteApplication{ 0 };
	std::atomic<bool> bUseTimestamps{ true };
	std::atomic<bool> bClampGround{ true };
	std::atomic<uint64> Sent{ 0 };
	std::atomic<uint64> SendErrors{ 0 };

private:
	const int32 Port;
	const uint8 Exercise;
	const FString Address;
	bool bMulticast = false;
	mutable FCriticalSection Lock;
	FSocket* Socket = nullptr;
	TSharedPtr<FInternetAddr> Destination;
	std::vector<uint8_t> Buffer;
	FString Summary;
};

class FGeoDisSource final : public IGeoEntitySource, public FRunnable
{
public:
	FGeoDisSource(uint32 InSourceId, const TSharedRef<FGeoDisLink, ESPMode::ThreadSafe>& InLink);
	virtual ~FGeoDisSource() override;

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

private:
	void SetState(EGeoSourceState State, const FString& Message);

	const uint32 SourceId;
	TSharedRef<FGeoDisLink, ESPMode::ThreadSafe> Link;
	TSharedPtr<FGeoEntityQueue, ESPMode::ThreadSafe> Queue;
	FRunnableThread* Thread = nullptr;
	std::atomic<bool> bStopping{ false };

	mutable FCriticalSection StatusLock;
	FGeoEntitySourceStatus Status;
};
