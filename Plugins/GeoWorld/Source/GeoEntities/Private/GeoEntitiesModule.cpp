// =============================================================================
//  Modulo GeoEntities (Fase 7): i comandi geo.Entities.* e la riga del
//  riquadro della posizione.
// =============================================================================
#include "Modules/ModuleManager.h"

#include "GeoCoreModule.h"
#include "GeoConsoleArgs.h"
#include "GeoCigiSubsystem.h"
#include "GeoDisSubsystem.h"
#include "GeoEntitySettings.h"
#include "GeoEntitySubsystem.h"
#include "GeoPositionHudSubsystem.h"
#include "Geo/Ellipsoid.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"

namespace GeoEntitiesConsole
{
	static void Report(const FString& Message, const FColor& Colour = FColor::Cyan)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Message);
		if (GEngine) { GEngine->AddOnScreenDebugMessage(-1, 10.0f, Colour, Message); }
	}

	static UGeoEntitySubsystem* Get(UWorld* World)
	{
		UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
		if (!Entities) { Report(TEXT("Entita' non disponibili in questo mondo."), FColor::Red); }
		return Entities;
	}

	static void ReportState(const UGeoEntitySubsystem* Entities)
	{
		const FGeoEntityStats Stats = Entities->GetStats();
		if (!Entities->IsListening())
		{
			Report(TEXT("Entita': nessuna sorgente. geo.Entities.Listen (e fuori: geoworld demo-entities)"), FColor::Yellow);
		}
		for (const FString& Line : Entities->DescribeSources()) { Report(TEXT("  ") + Line); }
		Report(FString::Printf(TEXT("Entita': %d nel registro, %d a schermo (entro %.0f km, al massimo %d), %d con la forma di ripiego"),
			Stats.Entita, Stats.Attori, Entities->GetActorRadiusM() / 1000.0, Entities->GetMaxActors(), Stats.Ripieghi));
		Report(FString::Printf(TEXT("  %lld aggiornamenti (%.0f al secondo), %lld in disordine, %lld rientri saltati; rientro %.2f s, se ne va dopo %.1f s di silenzio"),
			Stats.Aggiornamenti, Stats.AggiornamentiAlSecondo, Stats.InRitardo, Stats.Salti, Entities->GetBlendSeconds(), Entities->GetTimeoutSeconds()));
		if (Stats.bGeoideDiRipiego)
		{
			Report(TEXT("  Quote sul livello del mare alzate di 48 m (l'Italia): per il geoide vero apri il dataset dell'acqua (geo.Water.Open)."), FColor::Yellow);
		}
	}
}

// --- geo.Entities.Listen ----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesListenCommand(
	TEXT("geo.Entities.Listen"),
	TEXT("geo.Entities.Listen [nome] - in ascolto della memoria condivisa (default GeoWorldEntities): aerei, veicoli, navi da un simulatore, o da 'geoworld demo-entities'."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		FString Error;
		if (!Entities->ListenSharedMemory(Args.Num() >= 1 ? Args[0] : FString(), Error))
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("Entita': %s"), *Error), FColor::Red);
			return;
		}
		GeoEntitiesConsole::Report(TEXT("Entita': in ascolto. Il generatore di prova: Pipeline> geoworld demo-entities (Torino; --lat --lon per altrove)"));
		GeoEntitiesConsole::ReportState(Entities);
	}));

// --- geo.Entities.Stop --------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoEntitiesStopCommand(
	TEXT("geo.Entities.Stop"),
	TEXT("Ferma tutte le sorgenti di entita' e le toglie dalla scena."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		Entities->StopAll();
		GeoEntitiesConsole::Report(TEXT("Entita': sorgenti ferme, scena vuota."));
	}));

// --- geo.Entities.List --------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesListCommand(
	TEXT("geo.Entities.List"),
	TEXT("geo.Entities.List [quante] - le sorgenti e le entita' piu' vicine: tipo, modello, posizione, velocita', estrapolazione (default 20)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		GeoEntitiesConsole::ReportState(Entities);
		const int32 Count = Args.Num() >= 1 ? FMath::Clamp(FCString::Atoi(*Args[0]), 1, 1000) : 20;
		for (const FString& Line : Entities->DescribeEntities(Count)) { GeoEntitiesConsole::Report(Line, FColor::White); }
	}));

// --- geo.Entities.Blend -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesBlendCommand(
	TEXT("geo.Entities.Blend"),
	TEXT("geo.Entities.Blend <s> - quanto dura il rientro morbido quando un aggiornamento non coincide con l'estrapolazione (0: salta subito; default 0,4)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		if (Args.Num() >= 1) { Entities->SetBlendSeconds(FCString::Atod(*Args[0])); }
		GeoEntitiesConsole::Report(FString::Printf(TEXT("Entita': rientro in %.2f s%s"), Entities->GetBlendSeconds(),
			Entities->GetBlendSeconds() <= 0.0 ? TEXT(" (salta: si vedono gli scatti)") : TEXT("")));
	}));

// --- geo.Entities.Timeout -----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesTimeoutCommand(
	TEXT("geo.Entities.Timeout"),
	TEXT("geo.Entities.Timeout <s> - un'entita' che tace da tanto se ne va (default 5)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		if (Args.Num() >= 1) { Entities->SetTimeoutSeconds(FCString::Atod(*Args[0])); }
		GeoEntitiesConsole::Report(FString::Printf(TEXT("Entita': se ne vanno dopo %.1f s di silenzio"), Entities->GetTimeoutSeconds()));
	}));

// --- geo.Entities.Radius ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesRadiusCommand(
	TEXT("geo.Entities.Radius"),
	TEXT("geo.Entities.Radius <m> [max] - fin dove un'entita' ha un attore, e quanti attori al massimo (i piu' vicini). Le altre restano nel registro."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		if (Args.Num() >= 1) { Entities->SetActorRadiusM(FCString::Atod(*Args[0])); }
		if (Args.Num() >= 2) { Entities->SetMaxActors(FCString::Atoi(*Args[1])); }
		GeoEntitiesConsole::Report(FString::Printf(TEXT("Entita': attori entro %.1f km, al massimo %d"),
			Entities->GetActorRadiusM() / 1000.0, Entities->GetMaxActors()));
	}));

// --- geo.Entities.Models ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesModelsCommand(
	TEXT("geo.Entities.Models"),
	TEXT("geo.Entities.Models [file|default] - la tabella dei modelli (tipo DIS o indice CIGI -> forma o asset), ricaricata a caldo; senza argomenti la elenca."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() >= 1)
		{
			TArray<FString> Errors;
			const FString Path = Args[0].Equals(TEXT("default"), ESearchCase::IgnoreCase) ? FString() : Args[0];
			Entities->LoadModelTable(Path, Errors);
			for (const FString& Error : Errors) { GeoEntitiesConsole::Report(TEXT("  ") + Error, FColor::Red); }
		}
		const GeoWorld::Entities::FModelTable& Table = Entities->GetModelTable();
		GeoEntitiesConsole::Report(FString::Printf(TEXT("Modelli: %s, %d regole (piu' quelle di serie)"),
			Entities->GetModelTablePath().IsEmpty() ? TEXT("la tabella di serie") : *Entities->GetModelTablePath(),
			static_cast<int32>(Table.NumFromFile())));
		for (const GeoWorld::Entities::FModelRule& Rule : Table.All())
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("  %-20s %s%s"), UTF8_TO_TCHAR(Rule.PatternText().c_str()),
				UTF8_TO_TCHAR(Rule.Model.Text.c_str()), Rule.bBuiltIn ? TEXT("   (di serie)") : TEXT("")), FColor::White);
		}
		for (const FString& Line : Entities->DescribeFileModels()) { GeoEntitiesConsole::Report(Line, FColor::White); }
		for (const FString& Missing : Entities->GetMissingAssets())
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("  l'asset %s non si carica: al suo posto una scatola"), *Missing), FColor::Red);
		}
	}));

// --- geo.Entities.Follow ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesFollowCommand(
	TEXT("geo.Entities.Follow"),
	TEXT("geo.Entities.Follow <nome|numero|off> - la camera del Play segue un'entita', da dietro e da sopra (es. geo.Entities.Follow AEREO-1)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1 || Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase) || Args[0] == TEXT("0"))
		{
			Entities->StopFollowing();
			GeoEntitiesConsole::Report(TEXT("Entita': la camera e' di nuovo tua."));
			return;
		}
		FString Who;
		if (!Entities->Follow(Args[0], Who))
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("Entita': non trovo '%s' (geo.Entities.List per i nomi)"), *Args[0]), FColor::Red);
			return;
		}
		const bool bPlaying = World && World->GetFirstPlayerController() != nullptr;
		GeoEntitiesConsole::Report(FString::Printf(TEXT("Entita': seguo %s%s"), *Who,
			bPlaying ? TEXT(" (geo.Entities.Follow off per smettere)") : TEXT(" appena parte il Play: nell'editor la camera la muovi tu")));
	}));

// --- geo.Entities.Labels ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesLabelsCommand(
	TEXT("geo.Entities.Labels"),
	TEXT("geo.Entities.Labels [0|1] - il nome sopra ogni entita' (magenta, con il tipo, se la forma e' di ripiego)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		Entities->SetLabelsEnabled(Args.Num() >= 1 ? FCString::Atoi(*Args[0]) != 0 : !Entities->AreLabelsEnabled());
		GeoEntitiesConsole::Report(FString::Printf(TEXT("Entita': nomi %s"), Entities->AreLabelsEnabled() ? TEXT("accesi") : TEXT("spenti")));
	}));

// --- geo.Entities.Debug -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesDebugCommand(
	TEXT("geo.Entities.Debug"),
	TEXT("geo.Entities.Debug [0|1] - la velocita' (verde: dove sara' fra un secondo; rossa: notizie ferme), l'errore che il rientro sta smaltendo (giallo), la distanza nei nomi."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		Entities->SetDebugOverlayEnabled(Args.Num() >= 1 ? FCString::Atoi(*Args[0]) != 0 : !Entities->IsDebugOverlayEnabled());
		GeoEntitiesConsole::Report(FString::Printf(TEXT("Entita': diagnostica %s"), Entities->IsDebugOverlayEnabled() ? TEXT("accesa") : TEXT("spenta")));
	}));

// ============================================================================
//  I modelli da file (docs/modelli-design.md)
// ============================================================================

// --- geo.Entities.ModelFolder ---------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesModelFolderCommand(
	TEXT("geo.Entities.ModelFolder"),
	TEXT("geo.Entities.ModelFolder [cartella] - la cartella dei modelli (anche fuori dal progetto): le regole 'file' della tabella partono da qui, le texture si cercano qui per nome. I modelli si rileggono."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() >= 1) { Entities->SetModelFolder(Args[0]); }
		const FString Folder = Entities->GetModelFolder();
		GeoEntitiesConsole::Report(Folder.IsEmpty()
			? FString(TEXT("Modelli: nessuna cartella (le regole 'file' vogliono percorsi assoluti)"))
			: FString::Printf(TEXT("Modelli: la cartella e' %s%s"), *Folder,
				IFileManager::Get().DirectoryExists(*Folder) ? TEXT("") : TEXT(" (NON ESISTE)")));
		const FString Problem = Entities->GetModelMaterialProblem();
		if (!Problem.IsEmpty()) { GeoEntitiesConsole::Report(Problem, FColor::Red); }
	}));

// --- geo.Entities.ModelInfo -----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesModelInfoCommand(
	TEXT("geo.Entities.ModelInfo"),
	TEXT("geo.Entities.ModelInfo <file> - legge un modello (.flt, .obj, .gltf, .glb) e dice cosa c'e': misure, DOF e loro limiti, switch, animazioni, texture trovate e no, avvisi. Senza argomenti, i modelli gia' letti."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		TArray<FString> Lines;
		if (Args.Num() < 1)
		{
			Lines = Entities->DescribeFileModels();
			GeoEntitiesConsole::Report(FString::Printf(TEXT("Modelli da file: %d (cartella: %s)"), Lines.Num(),
				Entities->GetModelFolder().IsEmpty() ? TEXT("nessuna") : *Entities->GetModelFolder()));
		}
		else if (!Entities->InspectModelFile(Args[0], Lines))
		{
			for (const FString& Line : Lines) { GeoEntitiesConsole::Report(Line, FColor::Red); }
			return;
		}
		for (const FString& Line : Lines) { GeoEntitiesConsole::Report(Line, FColor::White); }
	}));

// --- geo.Entities.ReloadModels --------------------------------------------------
static FAutoConsoleCommandWithWorld GeoEntitiesReloadModelsCommand(
	TEXT("geo.Entities.ReloadModels"),
	TEXT("Rilegge dal disco tutti i modelli da file (dopo averli cambiati), e rifa' gli attori."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		Entities->ReloadModels();
		GeoEntitiesConsole::Report(TEXT("Modelli: si rileggono."));
	}));

// --- geo.Entities.Dof -------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesDofCommand(
	TEXT("geo.Entities.Dof"),
	TEXT("geo.Entities.Dof <entita'> [dof] [imbardata] [beccheggio] [rollio] [x y z] - muove una parte del modello (gradi di OpenFlight: imbardata positiva a SINISTRA; metri), nei limiti del modello; e' la base, le articolazioni si sommano. Senza dof: l'elenco di DOF, switch, animazioni e il descrittore (articolazioni, regole, curve, attacchi, cavi)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1)
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Dof <entita'> [dof] [imbardata] [beccheggio] [rollio] [x y z]"), FColor::Red);
			return;
		}
		if (Args.Num() < 2)
		{
			TArray<FString> Lines;
			const bool bOk = Entities->DescribeEntityRig(Args[0], Lines);
			for (const FString& Line : Lines) { GeoEntitiesConsole::Report(Line, bOk ? FColor::White : FColor::Red); }
			return;
		}
		TArray<double> Values;
		for (int32 Index = 2; Index < Args.Num(); ++Index) { Values.Add(FCString::Atod(*Args[Index])); }
		FString Message;
		const bool bOk = Entities->SetEntityDof(Args[0], Args[1], Values, Message);
		GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
	}));

// --- geo.Entities.Switch ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesSwitchCommand(
	TEXT("geo.Entities.Switch"),
	TEXT("geo.Entities.Switch <entita'> <switch> <maschera> - sceglie la maschera di uno switch del modello (es. il danno: 0 intatto, 1 distrutto; dipende dal modello)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 3)
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Switch <entita'> <switch> <maschera> (geo.Entities.Dof <entita'> per i nomi)"), FColor::Red);
			return;
		}
		FString Message;
		const bool bOk = Entities->SetEntitySwitch(Args[0], Args[1], FCString::Atoi(*Args[2]), Message);
		GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
	}));

// --- geo.Entities.Animation -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesAnimationCommand(
	TEXT("geo.Entities.Animation"),
	TEXT("geo.Entities.Animation <entita'> [animazione|stop|reset] [loop|once] [velocita'] - fa girare un'animazione del modello (glTF: per nome o numero; default in loop, velocita' 1; negativa: all'indietro). Senza animazione: l'elenco."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1)
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Animation <entita'> [animazione|stop|reset] [loop|once] [velocita']"), FColor::Red);
			return;
		}
		if (Args.Num() < 2)
		{
			TArray<FString> Lines;
			const bool bOk = Entities->DescribeEntityRig(Args[0], Lines);
			for (const FString& Line : Lines) { GeoEntitiesConsole::Report(Line, bOk ? FColor::White : FColor::Red); }
			return;
		}
		bool bLoop = true;
		double Speed = 1.0;
		for (int32 Index = 2; Index < Args.Num(); ++Index)
		{
			if (Args[Index].Equals(TEXT("once"), ESearchCase::IgnoreCase)) { bLoop = false; }
			else if (Args[Index].Equals(TEXT("loop"), ESearchCase::IgnoreCase)) { bLoop = true; }
			else if (Args[Index].IsNumeric()) { Speed = FCString::Atod(*Args[Index]); }
			else
			{
				GeoEntitiesConsole::Report(FString::Printf(TEXT("'%s'? Dopo l'animazione: loop, once, o la velocita' (es. 0.5, -1)"), *Args[Index]), FColor::Red);
				return;
			}
		}
		FString Message;
		const bool bOk = Entities->SetEntityAnimation(Args[0], Args[1], bLoop, Speed, Message);
		GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
	}));

// --- geo.Entities.Articulate ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesArticulateCommand(
	TEXT("geo.Entities.Articulate"),
	TEXT("geo.Entities.Articulate <entita'> <dis:tipo|cigi:id|articolazione|parte|reset> [valori...] - un'articolazione a mano, come se arrivasse da un protocollo (convenzione di DIS: gradi, imbardata a DESTRA; metri). dis:4107 30 = torretta a 30 gradi; cigi:2 e una parte: imbardata beccheggio rollio x y z. Si somma alle regole e sostituisce il protocollo sulla stessa voce; reset toglie tutto."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 2)
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Articulate <entita'> <dis:tipo|cigi:id|articolazione|parte|reset> [valori...] (geo.Entities.Dof <entita'> per le voci)"), FColor::Red);
			return;
		}
		TArray<double> Values;
		for (int32 Index = 2; Index < Args.Num(); ++Index)
		{
			if (!Args[Index].IsNumeric())
			{
				GeoEntitiesConsole::Report(FString::Printf(TEXT("'%s' non e' un numero"), *Args[Index]), FColor::Red);
				return;
			}
			Values.Add(FCString::Atod(*Args[Index]));
		}
		FString Message;
		const bool bOk = Entities->SetEntityArticulation(Args[0], Args[1], Values, Message);
		GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
	}));

// --- geo.Entities.Curve -----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesCurveCommand(
	TEXT("geo.Entities.Curve"),
	TEXT("geo.Entities.Curve <entita'> <curva> [reverse|stop] [velocita'] - fa partire una curva del descrittore (il carrello che scende in 8 s; reverse: risale), o la ferma dov'e'."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 2)
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Curve <entita'> <curva> [reverse|stop] [velocita'] (geo.Entities.Dof <entita'> per le curve)"), FColor::Red);
			return;
		}
		bool bReverse = false;
		bool bStop = false;
		double Speed = 1.0;
		for (int32 Index = 2; Index < Args.Num(); ++Index)
		{
			if (Args[Index].Equals(TEXT("reverse"), ESearchCase::IgnoreCase) || Args[Index].Equals(TEXT("indietro"), ESearchCase::IgnoreCase)) { bReverse = true; }
			else if (Args[Index].Equals(TEXT("stop"), ESearchCase::IgnoreCase)) { bStop = true; }
			else if (Args[Index].IsNumeric() && FCString::Atod(*Args[Index]) > 0.0) { Speed = FCString::Atod(*Args[Index]); }
			else
			{
				GeoEntitiesConsole::Report(FString::Printf(TEXT("'%s'? Dopo la curva: reverse, stop, o la velocita' (positiva, es. 2)"), *Args[Index]), FColor::Red);
				return;
			}
		}
		FString Message;
		const bool bOk = Entities->PlayEntityCurve(Args[0], Args[1], bReverse, bStop, Speed, Message);
		GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
	}));

// --- geo.Entities.Store -----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesStoreCommand(
	TEXT("geo.Entities.Store"),
	TEXT("geo.Entities.Store <entita'> <stazione> <tipo|none> | <entita'> reset - mette un carico su una stazione (tipo di DIS, es. 2.1.225.1.1: il modello dalla tabella), la vuota (none), o torna ai carichi dei protocolli (reset). Serve un punto di attacco nel descrittore."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		const bool bReset = Args.Num() == 2 && Args[1].Equals(TEXT("reset"), ESearchCase::IgnoreCase);
		if (!bReset && (Args.Num() < 3 || !Args[1].IsNumeric()))
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Store <entita'> <stazione> <tipo|none>, o geo.Entities.Store <entita'> reset"), FColor::Red);
			return;
		}
		FString Message;
		const bool bOk = bReset ? Entities->SetEntityStore(Args[0], 0, TEXT("reset"), Message)
			: Entities->SetEntityStore(Args[0], FCString::Atoi(*Args[1]), Args[2], Message);
		GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
	}));

// --- geo.Entities.Collisions ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesCollisionsCommand(
	TEXT("geo.Entities.Collisions"),
	TEXT("geo.Entities.Collisions [on|off] - chi tocca chi: le ultime collisioni fra entita' a schermo (e degli aerei e delle munizioni con il terreno), con la velocita' e l'energia; on/off le accende o le spegne."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() > 0) { Entities->SetCollisionsEnabled(!Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase) && Args[0] != TEXT("0")); }
		for (const FString& Line : Entities->DescribeCollisions(20)) { GeoEntitiesConsole::Report(Line, FColor::White); }
	}));

// --- geo.Entities.Shapes ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesShapesCommand(
	TEXT("geo.Entities.Shapes"),
	TEXT("geo.Entities.Shapes [entita'|0|1] - le forme di collisione di un'entita' (scatole, capsule, sfere, per parte), o 1/0 per disegnarle tutte (linee arancioni)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() == 0 || Args[0] == TEXT("0") || Args[0] == TEXT("1"))
		{
			const bool bShow = Args.Num() > 0 ? Args[0] == TEXT("1") : !Entities->AreShapesVisible();
			Entities->SetShapesVisible(bShow);
			GeoEntitiesConsole::Report(bShow ? TEXT("Forme di collisione: disegnate") : TEXT("Forme di collisione: nascoste"));
			return;
		}
		TArray<FString> Lines;
		const bool bOk = Entities->DescribeEntityShapes(Args[0], Lines);
		for (const FString& Line : Lines) { GeoEntitiesConsole::Report(Line, bOk ? FColor::White : FColor::Red); }
	}));

// --- geo.Entities.HOT / HAT -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesHotCommand(
	TEXT("geo.Entities.HOT"),
	TEXT("geo.Entities.HOT [lat lon] - la quota del terreno disegnato (ellissoidica) in un punto, o sotto la camera (Height Of Terrain, come la chiede CIGI)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		double LatDeg = 0.0, LonDeg = 0.0;
		if (Args.Num() >= 2)
		{
			LatDeg = FCString::Atod(*Args[0]);
			LonDeg = FCString::Atod(*Args[1]);
		}
		else
		{
			GeoWorld::Core::FEcef Camera;
			TArray<UGeoEntitySubsystem::FEntityKey> Keys;
			FString Label;
			if (!Entities->ResolvePoint(TEXT("camera"), Camera, Keys, Label)) { GeoEntitiesConsole::Report(TEXT("Nessuna camera."), FColor::Red); return; }
			const GeoWorld::Core::FGeodetic Where = GeoWorld::Core::EcefToGeodetic(Camera);
			LatDeg = Where.LatRad / GeoWorld::Core::DegToRad;
			LonDeg = Where.LonRad / GeoWorld::Core::DegToRad;
		}
		double Height = 0.0;
		if (Entities->HeightOfTerrain(LatDeg, LonDeg, Height))
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("Terreno a %.6f %.6f: %.2f m (ellissoidica)"), LatDeg, LonDeg, Height));
		}
		else
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("Terreno a %.6f %.6f: non disegnato (tile non caricata)"), LatDeg, LonDeg), FColor::Yellow);
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesHatCommand(
	TEXT("geo.Entities.HAT"),
	TEXT("geo.Entities.HAT <entita'> - quanto un'entita' sta sopra il terreno disegnato (Height Above Terrain), m."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		GeoWorld::Core::FEcef Point;
		TArray<UGeoEntitySubsystem::FEntityKey> Keys;
		FString Label;
		if (Args.Num() < 1 || !Entities->ResolvePoint(Args[0], Point, Keys, Label) || Keys.Num() == 0)
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.HAT <entita'>"), FColor::Red);
			return;
		}
		double Above = 0.0;
		if (Entities->HeightAboveTerrain(Keys[0], Above)) { GeoEntitiesConsole::Report(FString::Printf(TEXT("%s: %.2f m sopra il terreno"), *Label, Above)); }
		else { GeoEntitiesConsole::Report(FString::Printf(TEXT("%s: il terreno sotto non e' disegnato"), *Label), FColor::Yellow); }
	}));

// --- geo.Entities.LOS -------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesLosCommand(
	TEXT("geo.Entities.LOS"),
	TEXT("geo.Entities.LOS <da> <a> - la linea di vista fra due entita' (o 'camera'): si vedono, o che cosa le separa (il terreno, un'altra entita' con la sua parte) e dove."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		GeoWorld::Core::FEcef From, To;
		TArray<UGeoEntitySubsystem::FEntityKey> Ignore;
		FString FromLabel, ToLabel;
		if (Args.Num() < 2 || !Entities->ResolvePoint(Args[0], From, Ignore, FromLabel) || !Entities->ResolvePoint(Args[1], To, Ignore, ToLabel))
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.LOS <entita'|camera> <entita'|camera>"), FColor::Red);
			return;
		}
		UGeoEntitySubsystem::FQueryHit Hit;
		const double Distance = (To - From).Length();
		if (!Entities->TraceSegment(From, To, true, true, Ignore, Hit))
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("%s e %s si vedono (%.0f m)"), *FromLabel, *ToLabel, Distance));
			return;
		}
		const GeoWorld::Core::FGeodetic Where = GeoWorld::Core::EcefToGeodetic(Hit.Point);
		GeoEntitiesConsole::Report(FString::Printf(TEXT("%s e %s non si vedono: %s%s a %.0f m da %s (di %.0f), a %.5f %.5f quota %.0f m"), *FromLabel, *ToLabel,
			Hit.bTerrain ? TEXT("il terreno") : *FString::Printf(TEXT("l'entita' %s"), *Hit.Label),
			Hit.PartName.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (parte '%s')"), *Hit.PartName), Hit.DistanceM, *FromLabel, Distance,
			Where.LatRad / GeoWorld::Core::DegToRad, Where.LonRad / GeoWorld::Core::DegToRad, Where.HeightM), FColor::Yellow);
	}));

// --- geo.Entities.Lights / Attitude / MotionEffects -------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesLightsCommand(
	TEXT("geo.Entities.Lights"),
	TEXT("geo.Entities.Lights [entita'|0|1] - le luci delle entita' (navigazione, anticollisione, fari, punti luce del modello; le accende il protocollo o la notte): l'elenco di un'entita', o 1/0 per accenderle o spegnerle tutte."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() == 0 || Args[0] == TEXT("0") || Args[0] == TEXT("1"))
		{
			const bool bOn = Args.Num() > 0 ? Args[0] == TEXT("1") : !Entities->AreLightsEnabled();
			Entities->SetLightsEnabled(bOn);
			GeoEntitiesConsole::Report(bOn ? TEXT("Luci delle entita': accese (come dice il protocollo, o la notte)") : TEXT("Luci delle entita': spente"));
			return;
		}
		TArray<FString> Lines;
		const bool bOk = Entities->DescribeEntityLights(Args[0], Lines);
		for (const FString& Line : Lines) { GeoEntitiesConsole::Report(Line, bOk ? FColor::White : FColor::Red); }
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesAttitudeCommand(
	TEXT("geo.Entities.Attitude"),
	TEXT("geo.Entities.Attitude [0|1] - l'assetto: chi sta appoggiato segue la pendenza del terreno (quattro punti), le navi beccheggiano e rollano sulle onde."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		const bool bOn = Args.Num() > 0 ? Args[0] != TEXT("0") : !Entities->IsAttitudeEnabled();
		Entities->SetAttitudeEnabled(bOn);
		GeoEntitiesConsole::Report(bOn ? TEXT("Assetto su terreno e onde: acceso") : TEXT("Assetto: spento (solo la quota)"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesMotionEffectsCommand(
	TEXT("geo.Entities.MotionEffects"),
	TEXT("geo.Entities.MotionEffects [0|1] - gli effetti del moto: lo scarico dei motori, la polvere dietro chi corre (non sul bagnato), le scie di condensazione sotto i -40 gradi, la scia delle navi."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		const bool bOn = Args.Num() > 0 ? Args[0] != TEXT("0") : !Entities->AreMotionEffectsEnabled();
		Entities->SetMotionEffectsEnabled(bOn);
		GeoEntitiesConsole::Report(bOn ? TEXT("Effetti del moto: accesi") : TEXT("Effetti del moto: spenti"));
	}));

// --- geo.Entities.Damage ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesDamageCommand(
	TEXT("geo.Entities.Damage"),
	TEXT("geo.Entities.Damage <entita'> [0|1|2|3|reset|hit <parte> <kJ>] - il danno: senza altro lo stato (livello, salute delle parti, fumo, fuoco); un livello (0 intatto .. 3 distrutto: brucia e le parti volano via), reset la ripara, hit un colpo di tanti kJ su una parte."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1)
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Damage <entita'> [0|1|2|3|reset|hit <parte> <kJ>]"), FColor::Red);
			return;
		}
		FString Message;
		bool bOk = true;
		if (Args.Num() == 1)
		{
			TArray<FString> Lines;
			bOk = Entities->DescribeEntityDamage(Args[0], Lines);
			for (const FString& Line : Lines) { GeoEntitiesConsole::Report(Line, bOk ? FColor::White : FColor::Red); }
			return;
		}
		if (Args[1].Equals(TEXT("reset"), ESearchCase::IgnoreCase)) { bOk = Entities->SetEntityDamageLevel(Args[0], -1, Message); }
		else if (Args[1].Equals(TEXT("hit"), ESearchCase::IgnoreCase) && Args.Num() >= 4 && Args[3].IsNumeric())
		{
			bOk = Entities->HitEntity(Args[0], Args[2], FCString::Atod(*Args[3]) * 1000.0, Message);
		}
		else if (Args[1].IsNumeric()) { bOk = Entities->SetEntityDamageLevel(Args[0], FMath::Clamp(FCString::Atoi(*Args[1]), 0, 3), Message); }
		else
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Damage <entita'> [0|1|2|3|reset|hit <parte> <kJ>]"), FColor::Red);
			return;
		}
		GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
	}));

// --- geo.Entities.Thermal ---------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesThermalCommand(
	TEXT("geo.Entities.Thermal"),
	TEXT("geo.Entities.Thermal [entita'] [soak] - la termica: senza argomenti il mondo (sole, nuvole) e quante entita'; con un'entita' le sue zone (scafo, motore, scarico...) con le temperature; soak la porta a regime adesso (soak da solo: tutte)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		const bool bSoak = Args.Num() > 0 && Args.Last().Equals(TEXT("soak"), ESearchCase::IgnoreCase);
		if (bSoak)
		{
			FString Message;
			const bool bOk = Entities->SoakEntityThermal(Args.Num() > 1 ? Args[0] : FString(), Message);
			GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
			return;
		}
		if (Args.Num() == 0)
		{
			for (const FString& Line : Entities->DescribeThermalEnvironment()) { GeoEntitiesConsole::Report(Line, FColor::White); }
			return;
		}
		TArray<FString> Lines;
		const bool bOk = Entities->DescribeEntityThermal(Args[0], Lines);
		for (const FString& Line : Lines) { GeoEntitiesConsole::Report(Line, bOk ? FColor::White : FColor::Red); }
	}));

// --- geo.Entities.ThermalView -----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesThermalViewCommand(
	TEXT("geo.Entities.ThermalView"),
	TEXT("geo.Entities.ThermalView [0|1] [min max] - i falsi colori: ogni parte del colore della temperatura della sua zona, da min (nero) a max (bianco) gradi; default -20 e 120."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		const bool bEnable = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : !Entities->IsThermalViewEnabled();
		const double MinC = Args.Num() > 1 ? FCString::Atod(*Args[1]) : -20.0;
		const double MaxC = Args.Num() > 2 ? FCString::Atod(*Args[2]) : 120.0;
		Entities->SetThermalView(bEnable, MinC, MaxC);
		GeoEntitiesConsole::Report(bEnable ? FString::Printf(TEXT("Falsi colori: da %.0f (nero) a %.0f gradi (bianco)"), MinC, FMath::Max(MaxC, MinC + 1.0))
			: FString(TEXT("Falsi colori: spenti")));
	}));

// --- geo.Entities.ThermalSpeed ----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesThermalSpeedCommand(
	TEXT("geo.Entities.ThermalSpeed"),
	TEXT("geo.Entities.ThermalSpeed <volte> - il tempo della termica: 1 come l'orologio, 60 un minuto al secondo (un motore si scalda in pochi secondi), 0 fermo."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1 || !Args[0].IsNumeric())
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("Termica: tempo x%.0f. Uso: geo.Entities.ThermalSpeed <volte>"), Entities->GetThermalSpeed()));
			return;
		}
		Entities->SetThermalSpeed(FCString::Atod(*Args[0]));
		GeoEntitiesConsole::Report(FString::Printf(TEXT("Termica: tempo x%.0f"), Entities->GetThermalSpeed()));
	}));

// --- geo.Entities.Engine ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoEntitiesEngineCommand(
	TEXT("geo.Entities.Engine"),
	TEXT("geo.Entities.Engine <entita'> <on|off|auto> - accende o spegne il motore di un'entita' a mano (la termica, i rotori), sopra il protocollo; auto torna al protocollo."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoEntitySubsystem* Entities = GeoEntitiesConsole::Get(World);
		if (!Entities) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		int32 State = -2;
		if (Args.Num() >= 2)
		{
			if (Args[1].Equals(TEXT("on"), ESearchCase::IgnoreCase) || Args[1] == TEXT("1")) { State = 1; }
			else if (Args[1].Equals(TEXT("off"), ESearchCase::IgnoreCase) || Args[1] == TEXT("0")) { State = 0; }
			else if (Args[1].Equals(TEXT("auto"), ESearchCase::IgnoreCase)) { State = -1; }
		}
		if (State == -2)
		{
			GeoEntitiesConsole::Report(TEXT("Uso: geo.Entities.Engine <entita'> <on|off|auto>"), FColor::Red);
			return;
		}
		FString Message;
		const bool bOk = Entities->SetEntityEngine(Args[0], State, Message);
		GeoEntitiesConsole::Report(Message, bOk ? FColor::Cyan : FColor::Red);
	}));

// ============================================================================
//  CIGI: GeoWorld come generatore di immagini (docs/manuale/22-cigi.md)
// ============================================================================

namespace GeoCigiConsole
{
	static UGeoCigiSubsystem* Get(UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = World ? World->GetSubsystem<UGeoCigiSubsystem>() : nullptr;
		if (!Cigi) { GeoEntitiesConsole::Report(TEXT("CIGI: nessun mondo (apri un livello)"), FColor::Red); }
		return Cigi;
	}

	/** "1", "on", "si'" -> vero; "0", "off", "no" -> falso; niente: il contrario di adesso. */
	static bool Switch(const TArray<FString>& Args, int32 Index, bool bNow)
	{
		if (!Args.IsValidIndex(Index)) { return !bNow; }
		const FString& Word = Args[Index];
		return Word == TEXT("1") || Word.Equals(TEXT("on"), ESearchCase::IgnoreCase) || Word.StartsWith(TEXT("si"), ESearchCase::IgnoreCase);
	}
}

// --- geo.Cigi.Listen ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoCigiListenCommand(
	TEXT("geo.Cigi.Listen"),
	TEXT("geo.Cigi.Listen [porta] [porta risposte] - GeoWorld fa da IG CIGI 3.3: ascolta l'host sulla porta UDP (default 8004) e risponde alla sua porta (default 8005; 0 = quella da cui scrive). Per provare: geoworld demo-cigi."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		const UGeoEntitySettings* Settings = GetDefault<UGeoEntitySettings>();
		const int32 Port = Args.Num() >= 1 ? FMath::Clamp(FCString::Atoi(*Args[0]), 1, 65535) : Settings->CigiPort;
		const int32 ReplyPort = Args.Num() >= 2 ? FMath::Clamp(FCString::Atoi(*Args[1]), 0, 65535) : Settings->CigiReplyPort;
		FString Error;
		if (!Cigi->Listen(Port, ReplyPort, Error))
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("CIGI: %s"), *Error), FColor::Red);
			return;
		}
		GeoEntitiesConsole::Report(FString::Printf(TEXT("CIGI: in ascolto sulla porta %d. Un host di prova: Pipeline> geoworld demo-cigi (--ig <questo PC> se e' su un'altra macchina)"), Port));
	}));

// --- geo.Cigi.Stop ------------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoCigiStopCommand(
	TEXT("geo.Cigi.Stop"),
	TEXT("Smette di fare da IG CIGI: chiude la porta, toglie le entita' dell'host, libera la camera."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		Cigi->Stop();
		GeoEntitiesConsole::Report(TEXT("CIGI: fermo."));
	}));

// --- geo.Cigi.Status ----------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoCigiStatusCommand(
	TEXT("geo.Cigi.Status"),
	TEXT("CIGI: la porta, l'host, i frame, le risposte mandate, l'ambiente dell'host, le cose che non gestiamo."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		for (const FString& Line : Cigi->Describe()) { GeoEntitiesConsole::Report(Line, FColor::White); }
	}));

// --- geo.Cigi.Views -----------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoCigiViewsCommand(
	TEXT("geo.Cigi.Views"),
	TEXT("CIGI: le viste dell'host (View Control e View Definition): entita', spostamento, angoli, campo."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		for (const FString& Line : Cigi->DescribeViews()) { GeoEntitiesConsole::Report(Line, FColor::White); }
	}));

// --- geo.Cigi.Camera ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoCigiCameraCommand(
	TEXT("geo.Cigi.Camera"),
	TEXT("geo.Cigi.Camera [0|1] [vista] - la camera del Play guarda dalla vista CIGI (default la 0, attaccata all'entita' che dice l'host). 0: la camera torna tua."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		const bool bOn = GeoCigiConsole::Switch(Args, 0, Cigi->DrivesCamera());
		const int32 View = Args.Num() >= 2 ? FCString::Atoi(*Args[1]) : Cigi->GetCameraView();
		Cigi->SetDriveCamera(bOn, View);
		GeoEntitiesConsole::Report(bOn ? FString::Printf(TEXT("CIGI: la camera guarda dalla vista %d"), Cigi->GetCameraView()) : FString(TEXT("CIGI: la camera e' di nuovo tua")));
	}));

// --- geo.Cigi.ViewWindows -----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoCigiViewWindowsCommand(
	TEXT("geo.Cigi.ViewWindows"),
	TEXT("geo.Cigi.ViewWindows [0|1] - le viste dell'host diverse da quella della camera si aprono in finestre loro (CIGI<n>, geo.Views.List). 0: si chiudono."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		Cigi->SetViewWindows(GeoCigiConsole::Switch(Args, 0, Cigi->OpensViewWindows()));
		GeoEntitiesConsole::Report(Cigi->OpensViewWindows()
			? FString(TEXT("CIGI: ogni vista dell'host (tranne quella della camera) in una finestra sua; ognuna ridisegna la scena"))
			: FString(TEXT("CIGI: le finestre delle viste si chiudono")));
	}));

// --- geo.Cigi.HideEntity ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoCigiHideCommand(
	TEXT("geo.Cigi.HideEntity"),
	TEXT("geo.Cigi.HideEntity [0|1] - l'entita' a cui e' attaccata la vista non si disegna (di serie si': la camera e' in cabina). 0 per una vista esterna."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		Cigi->SetHideViewEntity(GeoCigiConsole::Switch(Args, 0, Cigi->HidesViewEntity()));
		GeoEntitiesConsole::Report(Cigi->HidesViewEntity() ? TEXT("CIGI: l'entita' della vista e' nascosta") : TEXT("CIGI: l'entita' della vista si vede"));
	}));

// --- geo.Cigi.Environment -----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoCigiEnvironmentCommand(
	TEXT("geo.Cigi.Environment"),
	TEXT("geo.Cigi.Environment [0|1] - il cielo e il meteo seguono l'host (Celestial Sphere, Atmosphere, Weather Control). 0: restano i nostri."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		Cigi->SetDriveEnvironment(GeoCigiConsole::Switch(Args, 0, Cigi->DrivesEnvironment()));
		GeoEntitiesConsole::Report(Cigi->DrivesEnvironment() ? TEXT("CIGI: cielo e meteo dell'host") : TEXT("CIGI: cielo e meteo nostri"));
	}));

// --- geo.Cigi.LocalTime -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoCigiLocalTimeCommand(
	TEXT("geo.Cigi.LocalTime"),
	TEXT("geo.Cigi.LocalTime [0|1] - l'ora di Celestial Sphere e' locale (di serie no: UTC, come la ICD 3.3; alcuni host mandano quella locale)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoCigiSubsystem* Cigi = GeoCigiConsole::Get(World);
		if (!Cigi) { return; }
		Cigi->SetLocalTime(GeoCigiConsole::Switch(Args, 0, Cigi->UsesLocalTime()));
		GeoEntitiesConsole::Report(Cigi->UsesLocalTime() ? TEXT("CIGI: l'ora dell'host e' locale") : TEXT("CIGI: l'ora dell'host e' UTC"));
	}));

// ============================================================================
//  DIS: GeoWorld in una rete DIS (docs/manuale/23-dis.md)
// ============================================================================

namespace GeoDisConsole
{
	static UGeoDisSubsystem* Get(UWorld* World)
	{
		UGeoDisSubsystem* Dis = World ? World->GetSubsystem<UGeoDisSubsystem>() : nullptr;
		if (!Dis) { GeoEntitiesConsole::Report(TEXT("DIS: nessun mondo (apri un livello)"), FColor::Red); }
		return Dis;
	}
}

// --- geo.Dis.Listen -----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoDisListenCommand(
	TEXT("geo.Dis.Listen"),
	TEXT("geo.Dis.Listen [porta] [esercitazione] [indirizzo] - entra nella rete DIS: ascolta la porta UDP (default 3000) e l'esercitazione (default 1; 0 = tutte); l'indirizzo e' dove si pubblica (default il broadcast; un gruppo multicast 224-239.x.x.x per unirsi). Per provare: geoworld demo-dis --to 127.0.0.1."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoDisSubsystem* Dis = GeoDisConsole::Get(World);
		if (!Dis) { return; }
		const UGeoEntitySettings* Settings = GetDefault<UGeoEntitySettings>();
		const int32 Port = Args.Num() >= 1 ? FMath::Clamp(FCString::Atoi(*Args[0]), 1, 65535) : Settings->DisPort;
		const int32 Exercise = Args.Num() >= 2 ? FMath::Clamp(FCString::Atoi(*Args[1]), 0, 255) : Settings->DisExercise;
		const FString Address = Args.Num() >= 3 ? Args[2] : Settings->DisAddress;
		FString Error;
		if (!Dis->Listen(Port, Exercise, Address, Error))
		{
			GeoEntitiesConsole::Report(FString::Printf(TEXT("DIS: %s"), *Error), FColor::Red);
			return;
		}
		GeoEntitiesConsole::Report(FString::Printf(TEXT("DIS: in ascolto sulla porta %d, esercitazione %d. Una rete di prova: Pipeline> geoworld demo-dis --to 127.0.0.1"), Port, Exercise));
	}));

// --- geo.Dis.Stop -------------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoDisStopCommand(
	TEXT("geo.Dis.Stop"),
	TEXT("Esce dalla rete DIS: chiude la porta, toglie le entita' degli altri, smette di pubblicare."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoDisSubsystem* Dis = GeoDisConsole::Get(World);
		if (!Dis) { return; }
		Dis->Stop();
		GeoEntitiesConsole::Report(TEXT("DIS: fermo."));
	}));

// --- geo.Dis.Status -----------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoDisStatusCommand(
	TEXT("geo.Dis.Status"),
	TEXT("DIS: la porta, le PDU ricevute per tipo, quelle saltate (altre esercitazioni, le nostre), gli eventi, la pubblicazione."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoDisSubsystem* Dis = GeoDisConsole::Get(World);
		if (!Dis) { return; }
		for (const FString& Line : Dis->Describe()) { GeoEntitiesConsole::Report(Line, FColor::White); }
	}));

// --- geo.Dis.Events -----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoDisEventsCommand(
	TEXT("geo.Dis.Events"),
	TEXT("geo.Dis.Events [quanti] [0|1] - gli ultimi spari e detonazioni (default 10); il secondo numero accende o spegne il loro segno a schermo."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoDisSubsystem* Dis = GeoDisConsole::Get(World);
		if (!Dis) { return; }
		if (Args.Num() >= 2) { Dis->SetDrawEvents(Args[1] == TEXT("1")); }
		const int32 Count = Args.Num() >= 1 ? FMath::Clamp(FCString::Atoi(*Args[0]), 1, 20) : 10;
		for (const FString& Line : Dis->DescribeEvents(Count)) { GeoEntitiesConsole::Report(Line, FColor::White); }
	}));

// --- geo.Dis.Publish ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoDisPublishCommand(
	TEXT("geo.Dis.Publish"),
	TEXT("geo.Dis.Publish [0|1] [sito:applicazione:entita'] [tipo] [nome] - la camera del Play come un'entita' DIS per gli altri simulatori (es. geo.Dis.Publish 1 1:3001:1 1.2.105.1 GEOWORLD). Si manda quando chi ascolta sbaglierebbe di piu' di 1 m o 3 gradi, e ogni 5 s."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoDisSubsystem* Dis = GeoDisConsole::Get(World);
		if (!Dis) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		const bool bOn = Args.Num() >= 1 ? Args[0] == TEXT("1") : !Dis->IsPublishing();
		if (Args.Num() >= 2)
		{
			const GeoWorld::Dis::FPublisher::FSettings& Current = Dis->GetPublishSettings();
			GeoWorld::Dis::FEntityId Id = Current.Id;
			GeoWorld::Entities::FEntityKind Kind = Current.Kind;
			if (!GeoWorld::Dis::ParseIdText(TCHAR_TO_UTF8(*Args[1]), Id))
			{
				GeoEntitiesConsole::Report(FString::Printf(TEXT("DIS: '%s' non e' un id (sito:applicazione:entita', es. 1:3001:1)"), *Args[1]), FColor::Red);
				return;
			}
			if (Args.Num() >= 3 && !GeoWorld::Dis::ParseKindText(TCHAR_TO_UTF8(*Args[2]), Kind))
			{
				GeoEntitiesConsole::Report(FString::Printf(TEXT("DIS: '%s' non e' un tipo (sette numeri con i punti, es. 1.2.105.1)"), *Args[2]), FColor::Red);
				return;
			}
			Dis->SetPublishedEntity(Id, Kind, Args.Num() >= 4 ? Args[3] : FString(UTF8_TO_TCHAR(Current.Marking.c_str())));
		}
		if (bOn && !Dis->IsListening())
		{
			GeoEntitiesConsole::Report(TEXT("DIS: prima geo.Dis.Listen (si pubblica con lo stesso socket)"), FColor::Yellow);
			return;
		}
		Dis->SetPublishing(bOn);
		const GeoWorld::Dis::FPublisher::FSettings& S = Dis->GetPublishSettings();
		GeoEntitiesConsole::Report(bOn ? FString::Printf(TEXT("DIS: pubblico la camera come %s '%s' (tipo %s)"), UTF8_TO_TCHAR(S.Id.Text().c_str()),
			UTF8_TO_TCHAR(S.Marking.c_str()), UTF8_TO_TCHAR(S.Kind.Text().c_str())) : FString(TEXT("DIS: non pubblico piu'")));
	}));

// --- geo.Dis.Timestamps ---------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoDisTimestampsCommand(
	TEXT("geo.Dis.Timestamps"),
	TEXT("geo.Dis.Timestamps [0|1] - usa i timestamp delle PDU (di serie si'). 0: vale l'arrivo, per i simulatori che li mandano sbagliati (entita' che saltano avanti e indietro)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoDisSubsystem* Dis = GeoDisConsole::Get(World);
		if (!Dis) { return; }
		Dis->SetUseTimestamps(Args.Num() >= 1 ? Args[0] == TEXT("1") : !Dis->UsesTimestamps());
		GeoEntitiesConsole::Report(Dis->UsesTimestamps() ? TEXT("DIS: uso i timestamp") : TEXT("DIS: ignoro i timestamp (vale l'arrivo)"));
	}));

// --- geo.Dis.Clamp -------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoDisClampCommand(
	TEXT("geo.Dis.Clamp"),
	TEXT("geo.Dis.Clamp [0|1] - i veicoli di terra e le persone di DIS si appoggiano al NOSTRO terreno (di serie si': il loro simulatore ne ha un altro)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World)
	{
		UGeoDisSubsystem* Dis = GeoDisConsole::Get(World);
		if (!Dis) { return; }
		Dis->SetClampGround(Args.Num() >= 1 ? Args[0] == TEXT("1") : !Dis->ClampsGround());
		GeoEntitiesConsole::Report(Dis->ClampsGround() ? TEXT("DIS: terra e persone sul nostro terreno") : TEXT("DIS: terra e persone dove dicono loro"));
	}));

// ============================================================================
//  Il modulo: la riga del riquadro della posizione
// ============================================================================

namespace GeoEntitiesHud
{
	static void AddLines(const UWorld* World, const FVector& /*ViewLocation*/, FGeoHudLines& Lines)
	{
		const UGeoEntitySubsystem* Entities = World ? World->GetSubsystem<UGeoEntitySubsystem>() : nullptr;
		if (!Entities) { return; }
		const FString State = Entities->DescribeForHud();
		if (!State.IsEmpty()) { Lines.Emplace(TEXT("Entita'"), State); }
		const FString Followed = Entities->DescribeFollowed();
		if (!Followed.IsEmpty()) { Lines.Emplace(TEXT("Seguo"), Followed); }
		const UGeoCigiSubsystem* Cigi = World->GetSubsystem<UGeoCigiSubsystem>();
		const FString CigiState = Cigi ? Cigi->DescribeForHud() : FString();
		if (!CigiState.IsEmpty()) { Lines.Emplace(TEXT("CIGI"), CigiState); }
		const UGeoDisSubsystem* Dis = World->GetSubsystem<UGeoDisSubsystem>();
		const FString DisState = Dis ? Dis->DescribeForHud() : FString();
		if (!DisState.IsEmpty()) { Lines.Emplace(TEXT("DIS"), DisState); }
	}
}

class FGeoEntitiesModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		HudHandle = UGeoPositionHudSubsystem::ExtraLines().AddStatic(&GeoEntitiesHud::AddLines);
	}

	virtual void ShutdownModule() override
	{
		UGeoPositionHudSubsystem::ExtraLines().Remove(HudHandle);
	}

private:
	FDelegateHandle HudHandle;
};

IMPLEMENT_MODULE(FGeoEntitiesModule, GeoEntities)
