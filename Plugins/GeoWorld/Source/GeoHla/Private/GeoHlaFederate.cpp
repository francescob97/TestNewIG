#include "GeoHlaFederate.h"

#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"

#if WITH_GEOWORLD_HLA
// Le intestazioni dell'RTI (IEEE 1516-2010) sono codice di terzi: le loro
// specifiche di eccezione "throw (X)" sono del C++ di prima del 2017.
THIRD_PARTY_INCLUDES_START
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 5040)
#endif
#include <RTI/RTI1516.h>
#include <RTI/NullFederateAmbassador.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
THIRD_PARTY_INCLUDES_END
#include <map>
#include <memory>
#endif

using namespace GeoWorld;

// ============================================================================
//  Il collegamento
// ============================================================================

void FGeoHlaLink::SetSummary(const FString& Text)
{
	FScopeLock Guard(&Lock);
	Summary = Text;
}

FString FGeoHlaLink::GetSummary() const
{
	FScopeLock Guard(&Lock);
	return Summary;
}

// ============================================================================
//  La sorgente
// ============================================================================

FGeoHlaSource::FGeoHlaSource(uint32 InSourceId, const TSharedRef<FGeoHlaLink, ESPMode::ThreadSafe>& InLink)
	: SourceId(InSourceId)
	, Link(InLink)
{
}

FGeoHlaSource::~FGeoHlaSource()
{
	Close();
}

bool FGeoHlaSource::IsAvailable()
{
	return WITH_GEOWORLD_HLA != 0;
}

FString FGeoHlaSource::GetName() const
{
	return FString::Printf(TEXT("HLA '%s'"), *Link->GetConfig().Federation);
}

FString FGeoHlaSource::GetAddress() const
{
	return FString::Printf(TEXT("hla:%s"), *Link->GetConfig().Federation);
}

bool FGeoHlaSource::Open(const TSharedRef<FGeoEntityQueue, ESPMode::ThreadSafe>& InQueue, FString& OutError)
{
	if (!IsAvailable())
	{
		OutError = TEXT("GeoWorld e' stato compilato senza un RTI: imposta GEOWORLD_HLA_RTI (la cartella dell'RTI) e ricompila (docs/hla-design.md)");
		SetState(EGeoSourceState::Error, OutError);
		return false;
	}
	if (Thread) { return true; }
	Queue = InQueue;
	bStopping.store(false);
	SetState(EGeoSourceState::Waiting, FString::Printf(TEXT("entro nella federazione '%s'"), *Link->GetConfig().Federation));
	Thread = FRunnableThread::Create(this, TEXT("GeoHla federato"), 0, TPri_AboveNormal);
	if (!Thread)
	{
		OutError = TEXT("non riesco a far partire il thread del federato");
		SetState(EGeoSourceState::Error, OutError);
		return false;
	}
	return true;
}

void FGeoHlaSource::Close()
{
	if (Thread)
	{
		// Kill(true): Stop(), poi aspetta che Run() si dimetta dalla federazione ed esca.
		Thread->Kill(true);
		delete Thread;
		Thread = nullptr;
	}
	Queue.Reset();
	Link->bJoined.store(false);
	SetState(EGeoSourceState::Stopped, TEXT("fuori dalla federazione"));
}

FGeoEntitySourceStatus FGeoHlaSource::GetStatus() const
{
	FScopeLock Guard(&StatusLock);
	return Status;
}

void FGeoHlaSource::SetState(EGeoSourceState State, const FString& Message)
{
	FScopeLock Guard(&StatusLock);
	Status.State = State;
	Status.Message = Message;
}

void FGeoHlaSource::Deliver(Hla::FRprTranslator::FOutput& Out)
{
	const int32 Updates = static_cast<int32>(Out.Updates.size());
	if (Queue.IsValid())
	{
		for (Entities::FEntityUpdate& Update : Out.Updates) { Queue->Enqueue(MoveTemp(Update)); }
	}
	for (Dis::FFireEvent& Fire : Out.Fires) { Link->Fires.Enqueue(MoveTemp(Fire)); }
	for (Dis::FDetonationEvent& Detonation : Out.Detonations) { Link->Detonations.Enqueue(MoveTemp(Detonation)); }
	Out = Hla::FRprTranslator::FOutput{};
	FScopeLock Guard(&StatusLock);
	Status.Updates += static_cast<uint64>(Updates);
	if (Updates > 0) { Status.LastMessageSeconds = FPlatformTime::Seconds(); }
}

#if !WITH_GEOWORLD_HLA

uint32 FGeoHlaSource::Run()
{
	return 0;
}

#else

// ============================================================================
//  Il federato (con l'RTI)
// ============================================================================

namespace
{
	/** Le stringhe dell'RTI sono larghe: si passa per UTF-8 (i nomi del FOM sono ASCII). */
	std::string HlaUtf8(const std::wstring& Text)
	{
		std::string Result;
		for (wchar_t C : Text)
		{
			const uint32 U = static_cast<uint32>(C);
			if (U < 0x80) { Result.push_back(static_cast<char>(U)); }
			else if (U < 0x800) { Result.push_back(static_cast<char>(0xC0 | (U >> 6))); Result.push_back(static_cast<char>(0x80 | (U & 0x3F))); }
			else { Result.push_back(static_cast<char>(0xE0 | ((U >> 12) & 0x0F))); Result.push_back(static_cast<char>(0x80 | ((U >> 6) & 0x3F))); Result.push_back(static_cast<char>(0x80 | (U & 0x3F))); }
		}
		return Result;
	}

	std::wstring HlaWide(const std::string& Text)
	{
		std::wstring Result;
		for (char C : Text) { Result.push_back(static_cast<wchar_t>(static_cast<unsigned char>(C))); }
		return Result;
	}

	std::wstring HlaWide(const FString& Text) { return HlaWide(std::string(TCHAR_TO_UTF8(*Text))); }

	FString HlaText(const std::wstring& Text) { return FString(UTF8_TO_TCHAR(HlaUtf8(Text).c_str())); }

	std::vector<uint8_t> HlaBytes(const rti1516e::VariableLengthData& Data)
	{
		const uint8_t* Begin = static_cast<const uint8_t*>(Data.data());
		return std::vector<uint8_t>(Begin, Begin + Data.size());
	}

	/** Le chiamate dell'RTI: arrivano dentro evokeMultipleCallbacks, sul thread del federato. */
	class FHlaAmbassador final : public rti1516e::NullFederateAmbassador
	{
	public:
		explicit FHlaAmbassador(Hla::FRprTranslator& InTranslator) : Translator(InTranslator) {}

		std::map<rti1516e::AttributeHandle, std::string> AttributeNames;
		std::map<rti1516e::ParameterHandle, std::string> ParameterNames;
		std::map<rti1516e::InteractionClassHandle, std::string> InteractionNames;
		rti1516e::AttributeHandleSet Wanted;
		rti1516e::RTIambassador* Rti = nullptr;
		Hla::FRprTranslator::FOutput Out;

		virtual void discoverObjectInstance(rti1516e::ObjectInstanceHandle Object, rti1516e::ObjectClassHandle /*Class*/,
			std::wstring const& Name) override
		{
			const uint64 Id = ++NextId;
			Ids[Object] = Id;
			Translator.Discover(Id, HlaUtf8(Name), FPlatformTime::Seconds());
			// Gli attributi che non cambiano (il tipo, il nome) arriverebbero solo al loro prossimo invio: li si chiede subito.
			if (Rti && !Wanted.empty())
			{
				try { Rti->requestAttributeValueUpdate(Object, Wanted, rti1516e::VariableLengthData()); }
				catch (rti1516e::Exception&) {}
			}
		}

		virtual void discoverObjectInstance(rti1516e::ObjectInstanceHandle Object, rti1516e::ObjectClassHandle Class,
			std::wstring const& Name, rti1516e::FederateHandle /*Producer*/) override
		{
			discoverObjectInstance(Object, Class, Name);
		}

		virtual void reflectAttributeValues(rti1516e::ObjectInstanceHandle Object, rti1516e::AttributeHandleValueMap const& Values,
			rti1516e::VariableLengthData const& /*Tag*/, rti1516e::OrderType /*Sent*/, rti1516e::TransportationType /*Transport*/,
			rti1516e::SupplementalReflectInfo /*Info*/) override
		{
			const auto Found = Ids.find(Object);
			if (Found == Ids.end()) { return; }
			Hla::FValues Named;
			for (const auto& Pair : Values)
			{
				const auto Name = AttributeNames.find(Pair.first);
				if (Name != AttributeNames.end()) { Named[Name->second] = HlaBytes(Pair.second); }
			}
			Translator.Reflect(Found->second, Named, FPlatformTime::Seconds(), Out);
		}

		virtual void reflectAttributeValues(rti1516e::ObjectInstanceHandle Object, rti1516e::AttributeHandleValueMap const& Values,
			rti1516e::VariableLengthData const& Tag, rti1516e::OrderType Sent, rti1516e::TransportationType Transport,
			rti1516e::LogicalTime const& /*Time*/, rti1516e::OrderType /*Received*/, rti1516e::SupplementalReflectInfo Info) override
		{
			reflectAttributeValues(Object, Values, Tag, Sent, Transport, Info);
		}

		virtual void removeObjectInstance(rti1516e::ObjectInstanceHandle Object, rti1516e::VariableLengthData const& /*Tag*/,
			rti1516e::OrderType /*Sent*/, rti1516e::SupplementalRemoveInfo /*Info*/) override
		{
			const auto Found = Ids.find(Object);
			if (Found == Ids.end()) { return; }
			Translator.Remove(Found->second, FPlatformTime::Seconds(), Out);
			Ids.erase(Found);
		}

		virtual void receiveInteraction(rti1516e::InteractionClassHandle Class, rti1516e::ParameterHandleValueMap const& Values,
			rti1516e::VariableLengthData const& /*Tag*/, rti1516e::OrderType /*Sent*/, rti1516e::TransportationType /*Transport*/,
			rti1516e::SupplementalReceiveInfo /*Info*/) override
		{
			const auto ClassName = InteractionNames.find(Class);
			if (ClassName == InteractionNames.end()) { return; }
			Hla::FValues Named;
			for (const auto& Pair : Values)
			{
				const auto Name = ParameterNames.find(Pair.first);
				if (Name != ParameterNames.end()) { Named[Name->second] = HlaBytes(Pair.second); }
			}
			Translator.Interaction(ClassName->second, Named, FPlatformTime::Seconds(), Out);
		}

		virtual void receiveInteraction(rti1516e::InteractionClassHandle Class, rti1516e::ParameterHandleValueMap const& Values,
			rti1516e::VariableLengthData const& Tag, rti1516e::OrderType Sent, rti1516e::TransportationType Transport,
			rti1516e::LogicalTime const& /*Time*/, rti1516e::OrderType /*Received*/, rti1516e::SupplementalReceiveInfo Info) override
		{
			receiveInteraction(Class, Values, Tag, Sent, Transport, Info);
		}

	private:
		Hla::FRprTranslator& Translator;
		std::map<rti1516e::ObjectInstanceHandle, uint64> Ids;
		uint64 NextId = 0;
	};

	/** Le maniglie degli attributi di una classe, per nome (quelli che il FOM non ha si saltano). */
	rti1516e::AttributeHandleSet HlaAttributes(rti1516e::RTIambassador& Rti, rti1516e::ObjectClassHandle Class, const std::vector<std::string>& Names,
		std::map<rti1516e::AttributeHandle, std::string>& OutNames, std::vector<std::string>& OutMissing)
	{
		rti1516e::AttributeHandleSet Set;
		for (const std::string& Name : Names)
		{
			try
			{
				const rti1516e::AttributeHandle Handle = Rti.getAttributeHandle(Class, HlaWide(Name));
				Set.insert(Handle);
				OutNames[Handle] = Name;
			}
			catch (rti1516e::Exception&) { OutMissing.push_back(Name); }
		}
		return Set;
	}
}

uint32 FGeoHlaSource::Run()
{
	const FGeoHlaConfig& Config = Link->GetConfig();
	Hla::FRprTranslator::FSettings Settings;
	Settings.SourceId = SourceId;
	Hla::FRprTranslator Translator(Settings);
	FHlaAmbassador Ambassador(Translator);
	std::unique_ptr<rti1516e::RTIambassador> Rti;
	bool bJoined = false, bConnected = false;
	rti1516e::ObjectInstanceHandle Mine;
	bool bRegistered = false;
	rti1516e::ObjectClassHandle PublishClass;
	std::map<std::string, rti1516e::AttributeHandle> PublishHandles;
	const std::wstring Federation = HlaWide(Config.Federation);
	try
	{
		rti1516e::RTIambassadorFactory Factory;
		Rti = Factory.createRTIambassador();
		Ambassador.Rti = Rti.get();
		Rti->connect(Ambassador, rti1516e::HLA_EVOKED, HlaWide(Config.Connect));
		bConnected = true;
		std::vector<std::wstring> Modules;
		for (const FString& Module : Config.FomModules) { Modules.push_back(HlaWide(Module)); }
		try { Rti->createFederationExecution(Federation, Modules); }
		catch (rti1516e::FederationExecutionAlreadyExists&) {}
		Rti->joinFederationExecution(HlaWide(Config.FederateName), L"GeoWorld", Federation);
		bJoined = true;
		Link->bJoined.store(true);

		// Gli oggetti: le piattaforme (con le luci) e, per il resto, le entita' fisiche.
		std::vector<std::string> Missing;
		const rti1516e::ObjectClassHandle Physical = Rti->getObjectClassHandle(HlaWide(std::string(Hla::Rpr::PhysicalEntity)));
		const rti1516e::AttributeHandleSet PhysicalSet = HlaAttributes(*Rti, Physical, Hla::Rpr::PhysicalEntityAttributes(), Ambassador.AttributeNames, Missing);
		Rti->subscribeObjectClassAttributes(Physical, PhysicalSet);
		Ambassador.Wanted = PhysicalSet;
		PublishClass = Physical;
		try
		{
			const rti1516e::ObjectClassHandle Platform = Rti->getObjectClassHandle(HlaWide(std::string(Hla::Rpr::Platform)));
			std::vector<std::string> PlatformMissing;
			const rti1516e::AttributeHandleSet PlatformSet = HlaAttributes(*Rti, Platform, Hla::Rpr::PlatformAttributes(), Ambassador.AttributeNames, PlatformMissing);
			Rti->subscribeObjectClassAttributes(Platform, PlatformSet);
			PublishClass = Platform;
		}
		catch (rti1516e::Exception&) { Missing.push_back(Hla::Rpr::Platform); }

		// Le interazioni: gli spari e le detonazioni.
		for (const char* ClassName : { Hla::Rpr::WeaponFire, Hla::Rpr::MunitionDetonation })
		{
			try
			{
				const rti1516e::InteractionClassHandle Class = Rti->getInteractionClassHandle(HlaWide(std::string(ClassName)));
				Ambassador.InteractionNames[Class] = ClassName;
				for (const char* Parameter : { Hla::Rpr::FiringObjectIdentifier, Hla::Rpr::TargetObjectIdentifier, Hla::Rpr::FiringLocation,
					Hla::Rpr::InitialVelocityVector, Hla::Rpr::MunitionType, Hla::Rpr::FireControlSolutionRange, Hla::Rpr::DetonationLocation,
					Hla::Rpr::DetonationResultCode, Hla::Rpr::FinalVelocityVector })
				{
					try { Ambassador.ParameterNames[Rti->getParameterHandle(Class, HlaWide(std::string(Parameter)))] = Parameter; }
					catch (rti1516e::Exception&) {}
				}
				Rti->subscribeInteractionClass(Class);
			}
			catch (rti1516e::Exception&) { Missing.push_back(ClassName); }
		}

		// La pubblicazione della nostra entita' (la camera): gli attributi che il subsystem manda.
		{
			std::map<rti1516e::AttributeHandle, std::string> Names;
			std::vector<std::string> Unused;
			const rti1516e::AttributeHandleSet Set = HlaAttributes(*Rti, PublishClass, { Hla::Rpr::Spatial, Hla::Rpr::EntityType, Hla::Rpr::EntityIdentifier,
				Hla::Rpr::Marking, Hla::Rpr::ForceIdentifier, Hla::Rpr::DamageState, Hla::Rpr::PowerPlantOn }, Names, Unused);
			for (const auto& Pair : Names) { PublishHandles[Pair.second] = Pair.first; }
			Rti->publishObjectClassAttributes(PublishClass, Set);
		}

		FString MissingText;
		for (const std::string& Name : Missing) { MissingText += FString(MissingText.IsEmpty() ? TEXT("") : TEXT(", ")) + UTF8_TO_TCHAR(Name.c_str()); }
		SetState(EGeoSourceState::Receiving, FString::Printf(TEXT("nella federazione '%s'%s"), *Config.Federation,
			MissingText.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (il FOM non ha: %s)"), *MissingText)));

		double NextSummary = 0.0;
		while (!IsStopping())
		{
			Rti->evokeMultipleCallbacks(0.02, 0.1);
			Hla::FValues Values;
			while (Link->ToPublish.Dequeue(Values))
			{
				if (!bRegistered)
				{
					Mine = Rti->registerObjectInstance(PublishClass);
					bRegistered = true;
				}
				rti1516e::AttributeHandleValueMap Map;
				for (const auto& Pair : Values)
				{
					const auto Handle = PublishHandles.find(Pair.first);
					if (Handle != PublishHandles.end()) { Map[Handle->second] = rti1516e::VariableLengthData(Pair.second.data(), Pair.second.size()); }
				}
				if (!Map.empty())
				{
					Rti->updateAttributeValues(Mine, Map, rti1516e::VariableLengthData());
					++Link->Published;
				}
			}
			const double Now = FPlatformTime::Seconds();
			Translator.Tick(Now, Ambassador.Out);
			Deliver(Ambassador.Out);
			if (Now >= NextSummary)
			{
				NextSummary = Now + 0.5;
				const Hla::FRprTranslator::FStats& S = Translator.Stats();
				Link->SetSummary(FString::Printf(TEXT("%llu oggetti scoperti, %d vivi; %llu aggiornamenti di attributi, %llu valori illeggibili, %llu senza tipo o posizione; %llu tolti, %llu spariti; %llu spari, %llu detonazioni"),
					static_cast<unsigned long long>(S.Discovered), static_cast<int32>(Translator.Objects()), static_cast<unsigned long long>(S.Reflections),
					static_cast<unsigned long long>(S.BadValues), static_cast<unsigned long long>(S.WithoutSpatial), static_cast<unsigned long long>(S.Removed),
					static_cast<unsigned long long>(S.TimedOut), static_cast<unsigned long long>(S.Fires), static_cast<unsigned long long>(S.Detonations)));
				FScopeLock Guard(&StatusLock);
				Status.LastCount = static_cast<int32>(Translator.Objects());
			}
		}
	}
	catch (rti1516e::Exception& Error)
	{
		SetState(EGeoSourceState::Error, FString::Printf(TEXT("l'RTI: %s"), *HlaText(Error.what())));
	}
	catch (...)
	{
		SetState(EGeoSourceState::Error, TEXT("l'RTI ha lanciato un'eccezione sconosciuta"));
	}

	// Fuori: si toglie la nostra entita', ci si dimette, si chiude la federazione se si era gli ultimi.
	if (Rti)
	{
		try
		{
			if (bRegistered) { Rti->deleteObjectInstance(Mine, rti1516e::VariableLengthData()); }
			if (bJoined) { Rti->resignFederationExecution(rti1516e::CANCEL_THEN_DELETE_THEN_DIVEST); }
			try { Rti->destroyFederationExecution(Federation); }
			catch (rti1516e::Exception&) {}
			if (bConnected) { Rti->disconnect(); }
		}
		catch (rti1516e::Exception&) {}
	}
	Link->bJoined.store(false);
	return 0;
}

#endif
