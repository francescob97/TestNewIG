// =============================================================================
//  GeoHlaModule.cpp -- Il modulo HLA: i comandi geo.Hla.* e la riga del
//  riquadro. Il modulo si compila sempre; senza RTI i comandi lo dicono.
// =============================================================================
#include "Modules/ModuleManager.h"

#include "GeoConsoleArgs.h"
#include "GeoCoreModule.h"
#include "GeoEntitySettings.h"
#include "GeoHlaSubsystem.h"
#include "GeoPositionHudSubsystem.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

namespace GeoHlaConsole
{
	static void Report(const FString& Message, const FColor& Colour = FColor::Cyan)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Message);
		if (GEngine) { GEngine->AddOnScreenDebugMessage(-1, 8.0f, Colour, Message); }
	}

	static UGeoHlaSubsystem* Get(UWorld* World)
	{
		UGeoHlaSubsystem* Hla = World ? World->GetSubsystem<UGeoHlaSubsystem>() : nullptr;
		if (!Hla) { Report(TEXT("HLA: nessun mondo (apri un livello)"), FColor::Red); }
		return Hla;
	}
}

// --- geo.Hla.Join ---------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoHlaJoinCommand(
	TEXT("geo.Hla.Join"),
	TEXT("geo.Hla.Join [federazione] [moduli del FOM, separati da ;] [connessione all'RTI] - entra in una federazione HLA con l'RPR-FOM 2.0 (la crea se non c'e'). Serve un RTI: GeoWorld compilato con GEOWORLD_HLA_RTI. Senza: un gateway DIS-HLA e geo.Dis.Listen."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoHlaSubsystem* Hla = GeoHlaConsole::Get(World);
		if (!Hla) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		const UGeoEntitySettings* Settings = GetDefault<UGeoEntitySettings>();
		FString Error;
		if (!Hla->Join(Args.Num() >= 1 ? Args[0] : Settings->HlaFederation, Args.Num() >= 2 ? Args[1] : Settings->HlaFomModules,
			Args.Num() >= 3 ? Args[2] : Settings->HlaConnect, Settings->HlaFederateName, Error))
		{
			GeoHlaConsole::Report(FString::Printf(TEXT("HLA: %s"), *Error), FColor::Red);
			return;
		}
		GeoHlaConsole::Report(TEXT("HLA: entro nella federazione (geo.Hla.Status per vedere se l'RTI ha detto di si')"));
	}));

// --- geo.Hla.Leave --------------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoHlaLeaveCommand(
	TEXT("geo.Hla.Leave"),
	TEXT("Esce dalla federazione HLA: toglie la nostra entita', si dimette, toglie le entita' degli altri federati."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoHlaSubsystem* Hla = GeoHlaConsole::Get(World);
		if (!Hla) { return; }
		Hla->Leave();
		GeoHlaConsole::Report(TEXT("HLA: fuori."));
	}));

// --- geo.Hla.Status -------------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoHlaStatusCommand(
	TEXT("geo.Hla.Status"),
	TEXT("HLA: se c'e' l'RTI, la federazione, gli oggetti e gli attributi ricevuti, gli eventi, la pubblicazione."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoHlaSubsystem* Hla = GeoHlaConsole::Get(World);
		if (!Hla) { return; }
		for (const FString& Line : Hla->Describe()) { GeoHlaConsole::Report(Line, FColor::White); }
	}));

// --- geo.Hla.Publish ------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoHlaPublishCommand(
	TEXT("geo.Hla.Publish"),
	TEXT("geo.Hla.Publish [0|1] - la camera del Play come un'entita' dell'RPR-FOM (l'id, il tipo e il nome di geo.Dis.Publish), con le soglie di DIS."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoHlaSubsystem* Hla = GeoHlaConsole::Get(World);
		if (!Hla) { return; }
		const bool bOn = Args.Num() >= 1 ? Args[0] == TEXT("1") : !Hla->IsPublishing();
		if (bOn && !Hla->IsJoined())
		{
			GeoHlaConsole::Report(TEXT("HLA: prima geo.Hla.Join"), FColor::Yellow);
			return;
		}
		Hla->SetPublishing(bOn);
		GeoHlaConsole::Report(bOn ? TEXT("HLA: pubblico la camera") : TEXT("HLA: non pubblico piu'"));
	}));

class FGeoHlaModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		HudHandle = UGeoPositionHudSubsystem::ExtraLines().AddLambda([](const UWorld* World, const FVector& /*ViewLocation*/, FGeoHudLines& Lines)
		{
			const UGeoHlaSubsystem* Hla = World ? World->GetSubsystem<UGeoHlaSubsystem>() : nullptr;
			const FString State = Hla ? Hla->DescribeForHud() : FString();
			if (!State.IsEmpty()) { Lines.Emplace(TEXT("HLA"), State); }
		});
	}

	virtual void ShutdownModule() override
	{
		UGeoPositionHudSubsystem::ExtraLines().Remove(HudHandle);
	}

private:
	FDelegateHandle HudHandle;
};

IMPLEMENT_MODULE(FGeoHlaModule, GeoHla)
