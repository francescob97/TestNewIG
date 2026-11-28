#include "Sources/GeoDisSource.h"

#include "Common/UdpSocketBuilder.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Misc/ScopeLock.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

#include <string>

using namespace GeoWorld;

namespace
{
	/** Quanto aspetta il thread una PDU prima del battito e di guardare se deve fermarsi, s. */
	constexpr double DisWaitS = 0.1;
	/** La PDU piu' lunga (8 KB bastano: 144 byte + 255 parametri da 16 sono 4 KB). */
	constexpr int32 DisMaxDatagram = 8192;
	constexpr int32 DisReceiveBuffer = 4 * 1024 * 1024;
	/** Ogni quanto il thread aggiorna il riassunto per geo.Dis.Status, s. */
	constexpr double DisSummaryS = 0.5;
}

// ============================================================================
//  Il collegamento
// ============================================================================

FGeoDisLink::~FGeoDisLink()
{
	CloseSocket();
}

bool FGeoDisLink::OpenSocket(FString& OutError)
{
	FScopeLock Guard(&Lock);
	if (Socket) { return true; }
	ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!Sockets) { OutError = TEXT("nessun sottosistema dei socket"); return false; }
	FIPv4Address Ip;
	if (!FIPv4Address::Parse(Address, Ip))
	{
		OutError = FString::Printf(TEXT("'%s' non e' un indirizzo IPv4"), *Address);
		return false;
	}
	bMulticast = Ip.A >= 224 && Ip.A <= 239;
	FUdpSocketBuilder Builder(TEXT("GeoWorld DIS"));
	Builder.AsNonBlocking().AsReusable().WithBroadcast().BoundToPort(Port).WithReceiveBufferSize(DisReceiveBuffer).WithSendBufferSize(256 * 1024);
	if (bMulticast) { Builder.JoinedToGroup(Ip).WithMulticastLoopback().WithMulticastTtl(1); }
	Socket = Builder.Build();
	if (!Socket)
	{
		OutError = FString::Printf(TEXT("non riesco ad aprire la porta UDP %d (il firewall? un'altra applicazione senza 'riuso'?)"), Port);
		return false;
	}
	TSharedRef<FInternetAddr> To = Sockets->CreateInternetAddr();
	To->SetIp(Ip.Value);
	To->SetPort(Port);
	Destination = To;
	Buffer.resize(DisMaxDatagram);
	return true;
}

void FGeoDisLink::CloseSocket()
{
	FScopeLock Guard(&Lock);
	if (!Socket) { return; }
	Socket->Close();
	if (ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)) { Sockets->DestroySocket(Socket); }
	Socket = nullptr;
	Destination.Reset();
}

bool FGeoDisLink::IsOpen() const
{
	FScopeLock Guard(&Lock);
	return Socket != nullptr;
}

bool FGeoDisLink::Receive(std::vector<uint8_t>& OutData, double WaitSeconds)
{
	// Il socket cambia solo con il thread fermo (Open/Close della sorgente): qui senza lucchetto.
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
	return true;
}

bool FGeoDisLink::Send(const std::vector<uint8_t>& Data)
{
	FScopeLock Guard(&Lock);
	if (!Socket || !Destination.IsValid() || Data.empty()) { return false; }
	int32 Written = 0;
	const bool bOk = Socket->SendTo(Data.data(), static_cast<int32>(Data.size()), Written, *Destination) && Written == static_cast<int32>(Data.size());
	if (bOk) { ++Sent; }
	else { ++SendErrors; }
	return bOk;
}

void FGeoDisLink::SetSummary(const FString& Text)
{
	FScopeLock Guard(&Lock);
	Summary = Text;
}

FString FGeoDisLink::GetSummary() const
{
	FScopeLock Guard(&Lock);
	return Summary;
}

// ============================================================================
//  La sorgente
// ============================================================================

FGeoDisSource::FGeoDisSource(uint32 InSourceId, const TSharedRef<FGeoDisLink, ESPMode::ThreadSafe>& InLink)
	: SourceId(InSourceId)
	, Link(InLink)
{
}

FGeoDisSource::~FGeoDisSource()
{
	Close();
}

FString FGeoDisSource::GetName() const
{
	return FString::Printf(TEXT("DIS :%d (esercitazione %d)"), Link->GetPort(), static_cast<int32>(Link->GetExercise()));
}

FString FGeoDisSource::GetAddress() const
{
	return FString::Printf(TEXT("udp:%d"), Link->GetPort());
}

bool FGeoDisSource::Open(const TSharedRef<FGeoEntityQueue, ESPMode::ThreadSafe>& InQueue, FString& OutError)
{
	if (Thread) { return true; }
	if (!Link->OpenSocket(OutError))
	{
		SetState(EGeoSourceState::Error, OutError);
		return false;
	}
	Queue = InQueue;
	bStopping.store(false);
	SetState(EGeoSourceState::Waiting, FString::Printf(TEXT("ascolto la porta %d"), Link->GetPort()));
	Thread = FRunnableThread::Create(this, *FString::Printf(TEXT("GeoEntities DIS %d"), Link->GetPort()), 0, TPri_AboveNormal);
	if (!Thread)
	{
		OutError = TEXT("non riesco a far partire il thread di ricezione");
		Link->CloseSocket();
		SetState(EGeoSourceState::Error, OutError);
		return false;
	}
	return true;
}

void FGeoDisSource::Close()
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

FGeoEntitySourceStatus FGeoDisSource::GetStatus() const
{
	FScopeLock Guard(&StatusLock);
	return Status;
}

void FGeoDisSource::SetState(EGeoSourceState State, const FString& Message)
{
	FScopeLock Guard(&StatusLock);
	Status.State = State;
	Status.Message = Message;
}

uint32 FGeoDisSource::Run()
{
	Dis::FTranslator::FSettings Settings;
	Settings.SourceId = SourceId;
	Settings.Exercise = Link->GetExercise();
	Dis::FTranslator Translator(Settings);
	Dis::FPdu Pdu;
	Dis::FTranslator::FOutput Out;
	std::vector<uint8_t> Data;
	std::string Error;
	uint64 Broken = 0;
	double NextSummary = 0.0;

	const auto Deliver = [this, &Out]()
	{
		if (Queue.IsValid())
		{
			for (Entities::FEntityUpdate& Update : Out.Updates) { Queue->Enqueue(MoveTemp(Update)); }
		}
		for (Dis::FFireEvent& Fire : Out.Fires) { Link->Fires.Enqueue(MoveTemp(Fire)); }
		for (Dis::FDetonationEvent& Detonation : Out.Detonations) { Link->Detonations.Enqueue(MoveTemp(Detonation)); }
		Out = Dis::FTranslator::FOutput{};
	};

	while (!bStopping.load())
	{
		// Le manopole del game thread: le nostre entita', i timestamp, l'appoggio al terreno.
		const uint32 Own = Link->OwnSiteApplication.load();
		Translator.GetSettings().OwnSite = static_cast<uint16_t>(Own >> 16);
		Translator.GetSettings().OwnApplication = static_cast<uint16_t>(Own & 0xFFFF);
		Translator.GetSettings().bUseTimestamps = Link->bUseTimestamps.load();
		Translator.GetSettings().bClampGround = Link->bClampGround.load();

		const bool bGot = Link->Receive(Data, DisWaitS);
		const double Now = FPlatformTime::Seconds();
		if (bGot)
		{
			if (Dis::ParsePdu(Data.data(), Data.size(), Pdu, Error))
			{
				Translator.Process(Pdu, Now, Out);
				FScopeLock Guard(&StatusLock);
				Status.State = EGeoSourceState::Receiving;
				++Status.Messages;
				Status.LastMessageSeconds = Now;
			}
			else
			{
				++Broken;
				SetState(EGeoSourceState::Error, FString::Printf(TEXT("PDU illeggibile (%d byte): %s"), static_cast<int32>(Data.size()), UTF8_TO_TCHAR(Error.c_str())));
			}
		}
		Translator.Tick(Now, Out);
		const int32 Updates = static_cast<int32>(Out.Updates.size());
		Deliver();
		{
			FScopeLock Guard(&StatusLock);
			Status.Updates += static_cast<uint64>(Updates);
			Status.LastCount = static_cast<int32>(Translator.ActiveEntities());
			if (Status.State == EGeoSourceState::Receiving)
			{
				Status.Message = FString::Printf(TEXT("%d entita' da %d simulatori"), Status.LastCount, static_cast<int32>(Translator.Senders()));
			}
		}
		if (Now >= NextSummary)
		{
			NextSummary = Now + DisSummaryS;
			const Dis::FTranslator::FStats& S = Translator.Stats();
			Link->SetSummary(FString::Printf(
				TEXT("%llu PDU: %llu Entity State, %llu Entity State Update, %llu Fire, %llu Detonation, %llu d'altro tipo, %llu di altre esercitazioni, %llu nostre, %llu rotte; %llu tolte (disattivate), %llu sparite (12 s)"),
				static_cast<unsigned long long>(S.Pdus), static_cast<unsigned long long>(S.EntityStates), static_cast<unsigned long long>(S.EntityStateUpdates),
				static_cast<unsigned long long>(S.Fires), static_cast<unsigned long long>(S.Detonations), static_cast<unsigned long long>(S.OtherTypes),
				static_cast<unsigned long long>(S.OtherExercise), static_cast<unsigned long long>(S.Own), static_cast<unsigned long long>(Broken),
				static_cast<unsigned long long>(S.Removed), static_cast<unsigned long long>(S.TimedOut)));
		}
	}
	return 0;
}
