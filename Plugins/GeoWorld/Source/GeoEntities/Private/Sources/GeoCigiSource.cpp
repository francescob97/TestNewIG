#include "Sources/GeoCigiSource.h"

#include "Common/UdpSocketBuilder.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

using namespace GeoWorld;

namespace
{
	/** Quanto aspetta il thread un datagramma prima di guardare se deve fermarsi, s. */
	constexpr double CigiWaitS = 0.1;
	/** Il messaggio UDP piu' lungo (64 KB meno le intestazioni). */
	constexpr int32 CigiMaxDatagram = 65507;
	/** Il buffer di ricezione del sistema: abbastanza per qualche frame se il thread resta indietro. */
	constexpr int32 CigiReceiveBuffer = 2 * 1024 * 1024;
	/** Dopo tanto silenzio dell'host si dimentica la sessione (le entita' le toglie il registro). */
	constexpr double CigiForgetS = 10.0;
}

// ============================================================================
//  Il collegamento
// ============================================================================

FGeoCigiLink::~FGeoCigiLink()
{
	CloseSocket();
}

bool FGeoCigiLink::OpenSocket(FString& OutError)
{
	FScopeLock Guard(&Lock);
	if (Socket) { return true; }
	Socket = FUdpSocketBuilder(TEXT("GeoWorld CIGI"))
		.AsNonBlocking()
		.AsReusable()
		.BoundToPort(Port)
		.WithReceiveBufferSize(CigiReceiveBuffer)
		.WithSendBufferSize(256 * 1024)
		.Build();
	if (!Socket)
	{
		OutError = FString::Printf(TEXT("non riesco ad aprire la porta UDP %d (e' gia' usata? il firewall?)"), Port);
		return false;
	}
	Buffer.resize(CigiMaxDatagram);
	return true;
}

void FGeoCigiLink::CloseSocket()
{
	FScopeLock Guard(&Lock);
	if (!Socket) { return; }
	Socket->Close();
	if (ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)) { Sockets->DestroySocket(Socket); }
	Socket = nullptr;
	Host.Reset();
}

bool FGeoCigiLink::IsOpen() const
{
	FScopeLock Guard(&Lock);
	return Socket != nullptr;
}

bool FGeoCigiLink::Receive(std::vector<uint8_t>& OutData, double WaitSeconds)
{
	// Il socket cambia solo quando il thread e' fermo (Open/Close della sorgente): qui senza lucchetto.
	FSocket* Current = Socket;
	ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!Current || !Sockets)
	{
		FPlatformProcess::Sleep(static_cast<float>(WaitSeconds));
		return false;
	}
	if (!Current->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromSeconds(WaitSeconds))) { return false; }
	TSharedRef<FInternetAddr> From = Sockets->CreateInternetAddr();
	int32 Read = 0;
	if (!Current->RecvFrom(Buffer.data(), static_cast<int32>(Buffer.size()), Read, *From) || Read <= 0) { return false; }
	OutData.assign(Buffer.begin(), Buffer.begin() + Read);
	FScopeLock Guard(&Lock);
	// Si risponde all'indirizzo dell'host, alla porta delle risposte (0: a quella da cui ha scritto).
	if (ReplyPort > 0) { From->SetPort(ReplyPort); }
	Host = From;
	LastHeardSeconds = FPlatformTime::Seconds();
	return true;
}

bool FGeoCigiLink::SendToHost(const std::vector<uint8_t>& Data)
{
	FScopeLock Guard(&Lock);
	if (!Socket || !Host.IsValid() || Data.empty()) { return false; }
	int32 Written = 0;
	const bool bOk = Socket->SendTo(Data.data(), static_cast<int32>(Data.size()), Written, *Host) && Written == static_cast<int32>(Data.size());
	if (bOk) { ++Sent; }
	else { ++SendErrors; }
	return bOk;
}

bool FGeoCigiLink::GetHost(FString& OutAddress, double& OutLastHeardSeconds) const
{
	FScopeLock Guard(&Lock);
	if (!Host.IsValid()) { return false; }
	OutAddress = Host->ToString(true);
	OutLastHeardSeconds = LastHeardSeconds;
	return true;
}

// ============================================================================
//  La sorgente
// ============================================================================

FGeoCigiSource::FGeoCigiSource(uint32 InSourceId, const TSharedRef<FGeoCigiLink, ESPMode::ThreadSafe>& InLink)
	: SourceId(InSourceId)
	, Link(InLink)
{
}

FGeoCigiSource::~FGeoCigiSource()
{
	Close();
}

FString FGeoCigiSource::GetName() const
{
	return FString::Printf(TEXT("CIGI :%d"), Link->GetPort());
}

FString FGeoCigiSource::GetAddress() const
{
	return FString::Printf(TEXT("udp:%d"), Link->GetPort());
}

bool FGeoCigiSource::Open(const TSharedRef<FGeoEntityQueue, ESPMode::ThreadSafe>& InQueue, FString& OutError)
{
	if (Thread) { return true; }
	if (!Link->OpenSocket(OutError))
	{
		SetState(EGeoSourceState::Error, OutError);
		return false;
	}
	Queue = InQueue;
	bStopping.store(false);
	SetState(EGeoSourceState::Waiting, FString::Printf(TEXT("aspetto un host sulla porta %d"), Link->GetPort()));
	Thread = FRunnableThread::Create(this, *FString::Printf(TEXT("GeoEntities CIGI %d"), Link->GetPort()), 0, TPri_AboveNormal);
	if (!Thread)
	{
		OutError = TEXT("non riesco a far partire il thread di ricezione");
		Link->CloseSocket();
		SetState(EGeoSourceState::Error, OutError);
		return false;
	}
	return true;
}

void FGeoCigiSource::Close()
{
	if (Thread)
	{
		Thread->Kill(true);
		delete Thread;
		Thread = nullptr;
	}
	Link->CloseSocket();
	Queue.Reset();
	SetState(EGeoSourceState::Stopped, TEXT("ferma"));
}

FGeoEntitySourceStatus FGeoCigiSource::GetStatus() const
{
	FScopeLock Guard(&StatusLock);
	return Status;
}

void FGeoCigiSource::SetState(EGeoSourceState State, const FString& Message)
{
	FScopeLock Guard(&StatusLock);
	Status.State = State;
	Status.Message = Message;
}

uint32 FGeoCigiSource::Run()
{
	Cigi::FTranslator::FSettings Settings;
	Settings.SourceId = SourceId;
	Cigi::FTranslator Translator(Settings);
	Cigi::FMessage Message;
	Cigi::FTranslator::FOutput Out;
	std::vector<uint8_t> Data;
	std::string Error;
	double LastMessage = 0.0;
	bool bSession = false;

	while (!bStopping.load())
	{
		if (!Link->Receive(Data, CigiWaitS))
		{
			const double Now = FPlatformTime::Seconds();
			if (bSession && Now - LastMessage > CigiForgetS)
			{
				// L'host e' sparito: la prossima volta e' una sessione nuova.
				Translator.Reset();
				bSession = false;
				SetState(EGeoSourceState::Waiting, FString::Printf(TEXT("l'host tace da %.0f s; aspetto sulla porta %d"), CigiForgetS, Link->GetPort()));
			}
			continue;
		}
		const double Now = FPlatformTime::Seconds();
		if (!Cigi::ParseMessage(Data.data(), Data.size(), Message, Error))
		{
			SetState(EGeoSourceState::Error, FString::Printf(TEXT("messaggio illeggibile (%d byte): %s"), static_cast<int32>(Data.size()), UTF8_TO_TCHAR(Error.c_str())));
			continue;
		}
		Translator.Process(Message, Now, Out);
		LastMessage = Now;
		bSession = true;
		const int32 Updates = static_cast<int32>(Out.Updates.size());
		if (Queue.IsValid())
		{
			for (Entities::FEntityUpdate& Update : Out.Updates) { Queue->Enqueue(MoveTemp(Update)); }
		}

		FGeoCigiFrame Frame;
		Frame.ReceivedSeconds = Now;
		Frame.bBigEndian = Message.bBigEndian;
		Frame.IgControl = Out.IgControl;
		Frame.SimSeconds = Out.SimSeconds;
		Frame.bReset = Out.bReset;
		Frame.bSkyTimeChanged = Out.bSkyTimeChanged;
		Frame.SkyTime = Translator.SkyTime();
		Frame.bAtmosphereChanged = Out.bAtmosphereChanged;
		Frame.Atmosphere = Translator.Atmosphere();
		Frame.bWeatherChanged = Out.bWeatherChanged;
		Frame.Weather = Translator.Weather();
		Frame.bViewsChanged = Out.bViewsChanged;
		if (Out.bViewsChanged) { Frame.Views = Translator.Views(); }
		Frame.bSegmentsChanged = Out.bSegmentsChanged;
		if (Out.bSegmentsChanged) { Frame.Segments = Translator.Segments(); }
		Frame.HatHot = MoveTemp(Out.HatHot);
		Frame.LosSegments = MoveTemp(Out.LosSegments);
		Frame.LosVectors = MoveTemp(Out.LosVectors);
		Frame.Notes = MoveTemp(Out.Notes);
		if (Out.bHasIgControl) { Link->Frames.Enqueue(MoveTemp(Frame)); }

		FString HostAddress;
		double Heard = 0.0;
		Link->GetHost(HostAddress, Heard);
		FScopeLock Guard(&StatusLock);
		Status.State = Out.bHasIgControl ? EGeoSourceState::Receiving : EGeoSourceState::Error;
		Status.Message = Out.bHasIgControl
			? FString::Printf(TEXT("host %s, frame %u, %s"), *HostAddress, Out.IgControl.HostFrame,
				Out.IgControl.Mode == 0 ? TEXT("standby") : Out.IgControl.Mode == 3 ? TEXT("offline") : TEXT("operate"))
			: FString(TEXT("un messaggio senza IG Control per primo"));
		++Status.Messages;
		Status.Updates += static_cast<uint64>(Updates);
		Status.LastMessageSeconds = Now;
		Status.LastCount = static_cast<int32>(Translator.ActiveEntities());
	}
	return 0;
}
