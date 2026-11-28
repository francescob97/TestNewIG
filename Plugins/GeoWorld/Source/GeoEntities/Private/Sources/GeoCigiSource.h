// =============================================================================
//  GeoCigiSource.h -- La sorgente CIGI: un socket UDP e un thread che ascolta.
//  STRATO: UNREAL.
//
//  Il thread riceve i messaggi dell'host (porta 8004 per convenzione), li
//  legge (Cigi/CigiPackets.h) e li traduce (Cigi/CigiTranslator.h): le
//  entita' vanno nella coda del subsystem delle entita', come quelle della
//  memoria condivisa; il resto (l'ambiente, le viste, i segmenti, le domande,
//  il frame dell'host) va in una seconda coda, per UGeoCigiSubsystem, che sul
//  game thread applica e risponde.
//
//  Il socket e l'indirizzo dell'host stanno in un FGeoCigiLink condiviso: la
//  sorgente lo usa per ricevere (sul suo thread), il subsystem per mandare
//  (sul game thread). Mandare e ricevere sullo stesso socket UDP da due thread
//  si puo'; il lucchetto protegge solo l'indirizzo e il puntatore.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Containers/Queue.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Sources/GeoEntitySource.h"

#include "Cigi/CigiTranslator.h"

#include <atomic>
#include <map>
#include <string>
#include <vector>

class FSocket;
class FInternetAddr;

/** Quello che il thread consegna al game thread per ogni messaggio (oltre alle entita'). */
struct FGeoCigiFrame
{
	double ReceivedSeconds = 0.0;
	/** I numeri dell'host erano big-endian: si risponde nello stesso ordine. */
	bool bBigEndian = false;
	GeoWorld::Cigi::FIgControl IgControl;
	double SimSeconds = 0.0;
	bool bReset = false;
	bool bSkyTimeChanged = false;
	GeoWorld::Cigi::FSkyTime SkyTime;
	bool bAtmosphereChanged = false;
	GeoWorld::Cigi::FAtmosphereState Atmosphere;
	bool bWeatherChanged = false;
	GeoWorld::Cigi::FWeatherState Weather;
	bool bViewsChanged = false;
	std::map<uint16_t, GeoWorld::Cigi::FView> Views;
	bool bSegmentsChanged = false;
	std::map<uint32_t, GeoWorld::Cigi::FCollisionSegment> Segments;
	std::vector<GeoWorld::Cigi::FHatHotRequest> HatHot;
	std::vector<GeoWorld::Cigi::FLosSegmentRequest> LosSegments;
	std::vector<GeoWorld::Cigi::FLosVectorRequest> LosVectors;
	std::vector<std::string> Notes;
};

/** Il socket, l'host, la coda dei frame: fra la sorgente (il suo thread) e UGeoCigiSubsystem (il game thread). */
class FGeoCigiLink
{
public:
	FGeoCigiLink(int32 InPort, int32 InReplyPort) : Port(InPort), ReplyPort(InReplyPort) {}
	~FGeoCigiLink();

	bool OpenSocket(FString& OutError);
	void CloseSocket();
	bool IsOpen() const;

	/** Il thread della sorgente: un datagramma, aspettando al massimo WaitSeconds. False se non e' arrivato niente. */
	bool Receive(std::vector<uint8_t>& OutData, double WaitSeconds);
	/** Il game thread: all'host (quello dell'ultimo messaggio, alla porta delle risposte). False se non c'e'. */
	bool SendToHost(const std::vector<uint8_t>& Data);
	/** L'host e quando ha scritto l'ultima volta (FPlatformTime::Seconds). False se non ha mai scritto. */
	bool GetHost(FString& OutAddress, double& OutLastHeardSeconds) const;

	int32 GetPort() const { return Port; }
	int32 GetReplyPort() const { return ReplyPort; }

	TQueue<FGeoCigiFrame, EQueueMode::Spsc> Frames;
	std::atomic<uint64> Sent{ 0 };
	std::atomic<uint64> SendErrors{ 0 };

private:
	const int32 Port;
	const int32 ReplyPort;
	mutable FCriticalSection Lock;
	FSocket* Socket = nullptr;
	TSharedPtr<FInternetAddr> Host;
	double LastHeardSeconds = 0.0;
	std::vector<uint8_t> Buffer;
};

class FGeoCigiSource final : public IGeoEntitySource, public FRunnable
{
public:
	FGeoCigiSource(uint32 InSourceId, const TSharedRef<FGeoCigiLink, ESPMode::ThreadSafe>& InLink);
	virtual ~FGeoCigiSource() override;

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
	TSharedRef<FGeoCigiLink, ESPMode::ThreadSafe> Link;
	TSharedPtr<FGeoEntityQueue, ESPMode::ThreadSafe> Queue;
	FRunnableThread* Thread = nullptr;
	std::atomic<bool> bStopping{ false };

	mutable FCriticalSection StatusLock;
	FGeoEntitySourceStatus Status;
};
