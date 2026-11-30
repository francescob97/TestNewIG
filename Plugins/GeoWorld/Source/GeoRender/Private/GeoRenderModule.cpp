// =============================================================================
//  Modulo GeoRender. In Fase 1 contiene solo gli strumenti di verifica visiva;
//  dalla Fase 4 ospitera' il quadtree, la selezione LOD e la generazione mesh.
// =============================================================================
#include "Modules/ModuleManager.h"

#include "GeoFlyPawn.h"
#include "GeoPositionHudSubsystem.h"
#include "GeoMarkerActor.h"
#include "Georeference/GeoTransformComponent.h"
#include "Buildings/GeoBuildingsSubsystem.h"
#include "Imagery/GeoImagerySubsystem.h"
#include "Lod/GeoQuadtreeSubsystem.h"
#include "Roads/GeoRoadsSubsystem.h"
#include "Roads/GeoStreetLightsSubsystem.h"
#include "Sky/GeoSkySubsystem.h"
#include "Terrain/GeoTerrainSubsystem.h"
#include "Streaming/GeoBuildingStreamingSubsystem.h"
#include "Streaming/GeoImageryStreamingSubsystem.h"
#include "Streaming/GeoVectorStreamingSubsystem.h"
#include "Streaming/GeoVegetationStreamingSubsystem.h"
#include "Streaming/GeoWaterStreamingSubsystem.h"
#include "Vegetation/GeoVegetationSubsystem.h"
#include "Water/GeoWaterSubsystem.h"
#include "Weather/GeoWeatherSubsystem.h"
#include "Streaming/GeoTileStreamingSubsystem.h"
#include "Georeference/GeoreferenceSubsystem.h"
#include "Georeference/GeoPlaces.h"
#include "Georeference/GeoWorldTypes.h"
#include "GeoCoreModule.h"
#include "GeoConsoleArgs.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Geo/GeoFormat.h"
#include "Geo/GeoUnits.h"
#include "Tiles/TilingScheme.h"

#include <cmath>

IMPLEMENT_MODULE(FDefaultModuleImpl, GeoRender)

namespace GeoMarkers
{
	// I luoghi vivono in GeoCore/Public/Georeference/GeoPlaces.h: la stessa
	// tabella che usa geo.Goto. Averne due copie significa vederle divergere.
	// Qui si sceglie solo QUALI marcare: i cubi servono a controllare che la
	// geodesia metta le cose al posto giusto, e cinque punti sparsi bastano.
	static const TCHAR* MarkedPlaces[] =
	{
		TEXT("Colosseo"), TEXT("Duomo"), TEXT("Pisa"),
		TEXT("MonteBianco"), TEXT("Etna"),
	};
}

// --- geo.SpawnMarkers -------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoSpawnMarkersCommand(
	TEXT("geo.SpawnMarkers"),
	TEXT("Piazza i cubi di verifica sui punti noti dell'Italia."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		if (!World)
		{
			return;
		}

		int32 SpawnedCount = 0;

		for (const TCHAR* PlaceName : GeoMarkers::MarkedPlaces)
		{
			// NOTA UE: SpawnActor richiede i parametri di spawn se vogliamo
			// impostare proprieta' PRIMA che l'attore sia completamente
			// inizializzato. Qui ci basta il caso semplice: spawn e poi
			// configurazione, perche' UGeoTransformComponent si riposiziona da
			// solo appena gli si cambia la coordinata.
			const GeoWorld::Places::FNamedPlace* Place = GeoWorld::Places::Find(PlaceName);
			if (!Place) { continue; }

			AGeoMarkerActor* Marker = World->SpawnActor<AGeoMarkerActor>();
			if (!Marker)
			{
				continue;
			}

			Marker->Label = Place->Name;

#if WITH_EDITOR
			// NOTA UE: SetActorLabel (il nome leggibile nel World Outliner)
			// esiste SOLO nelle build con editor. Senza la guardia il progetto
			// compila nell'editor e poi si rompe al packaging.
			Marker->SetActorLabel(Place->Name);
#endif
			// Quota SUL SUOLO zero: il cubo sta sul terreno, non sospeso. La
			// conversione da ortometrica a ellissoidica la fa ToGeodetic.
			Marker->GetGeoTransform()->SetGeoCoordinate(
				FGeoCoordinate::FromGeodetic(GeoWorld::Places::ToGeodetic(*Place, 0.0)));

			++SpawnedCount;
		}

		const FString Message = FString::Printf(TEXT("[GeoWorld] %d marker piazzati."), SpawnedCount);
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Message);
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(-1, 8.0f, FColor::Cyan, Message);
		}
	}));

// --- geo.ClearMarkers -------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoClearMarkersCommand(
	TEXT("geo.ClearMarkers"),
	TEXT("Rimuove tutti i marker di verifica."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		if (!World)
		{
			return;
		}

		// NOTA UE: TActorIterator e' il modo corretto di iterare gli attori di
		// un mondo. Non si puo' distruggere mentre si itera, quindi si raccoglie
		// prima e si distrugge dopo.
		TArray<AActor*> ToDestroy;
		for (TActorIterator<AGeoMarkerActor> It(World); It; ++It)
		{
			ToDestroy.Add(*It);
		}

		for (AActor* Actor : ToDestroy)
		{
			Actor->Destroy();
		}

		UE_LOG(LogGeoWorld, Log, TEXT("[GeoWorld] %d marker rimossi."), ToDestroy.Num());
	}));


// ============================================================================
//  geo.Diag -- diagnostica del jitter.
//
//  PERCHE' ESISTE: "il cubo balla" ha almeno tre cause completamente diverse,
//  visivamente quasi identiche e con rimedi opposti:
//
//    1. il Tick del subsystem non gira  -> il rebasing non parte mai e la
//       camera resta a coordinate enormi;
//    2. il rebasing gira ma la soglia e' troppo alta per il caso d'uso;
//    3. le coordinate sono piccole e corrette, e a ballare e' l'ANTIALIASING
//       TEMPORALE (TSR/TAA), che su uno spigolo netto contro il cielo vuoto
//       produce esattamente un tremolio orizzontale.
//
//  Discutere di impressioni visive fa perdere pomeriggi. Questo comando stampa
//  i tre numeri che distinguono i casi e propone un verdetto.
// ============================================================================

namespace GeoDiag
{
	/**
	 * Distanza fra due float consecutivi (ULP) alla magnitudine data, in unita'
	 * Unreal. E' la "granularita'" con cui un float puo' rappresentare una
	 * posizione: se vale 30 unita', nessuna geometria potra' mai stare ferma
	 * meglio di 30 cm, per quanto giusta sia la matematica a monte.
	 */
	static double FloatUlpAt(double MagnitudeUu)
	{
		const float AsFloat = static_cast<float>(FMath::Abs(MagnitudeUu));
		if (AsFloat <= 0.0f)
		{
			return 0.0;
		}
		const float NextFloat = std::nextafterf(AsFloat, AsFloat * 2.0f);
		return static_cast<double>(NextFloat) - static_cast<double>(AsFloat);
	}

	static int32 GetCVarInt(const TCHAR* Name, int32 Fallback)
	{
		if (const IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			return Variable->GetInt();
		}
		return Fallback;
	}

	static const TCHAR* AntiAliasingName(int32 Method)
	{
		switch (Method)
		{
			case 0:  return TEXT("nessuno");
			case 1:  return TEXT("FXAA");
			case 2:  return TEXT("TAA (temporale)");
			case 3:  return TEXT("MSAA");
			case 4:  return TEXT("TSR (temporale)");
			default: return TEXT("sconosciuto");
		}
	}

	static void Line(const FString& Text, const FColor& Color = FColor::White)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Text);
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(-1, 25.0f, Color, Text);
		}
	}
}

static FAutoConsoleCommandWithWorld GeoDiagCommand(
	TEXT("geo.Diag"),
	TEXT("Diagnostica del jitter: stampa i numeri che distinguono precisione, rebasing e antialiasing."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		if (!World)
		{
			return;
		}

		UGeoreferenceSubsystem* Georeference = World->GetSubsystem<UGeoreferenceSubsystem>();
		if (!Georeference)
		{
			GeoDiag::Line(TEXT("[geo.Diag] Subsystem assente in questo mondo."), FColor::Red);
			return;
		}

		const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();
		const double ThresholdKm = Georeference->GetRebaseThresholdMeters() / 1000.0;
		const uint64 TickCount = Georeference->GetTickCount();

		GeoDiag::Line(TEXT("================ geo.Diag ================"), FColor::Cyan);

		// --- 1. Il tick gira? E' la domanda che va risolta per prima: se la
		//        risposta e' no, tutto il resto e' rumore.
		GeoDiag::Line(FString::Printf(TEXT("Tick eseguiti     : %llu"), TickCount),
			TickCount == 0 ? FColor::Red : FColor::Green);

		GeoDiag::Line(FString::Printf(TEXT("Rebase eseguiti   : %u   (auto: %s, soglia %.2f km)"),
			Georeference->GetRebaseCount(),
			Georeference->IsAutoRebaseEnabled() ? TEXT("ON") : TEXT("OFF"),
			ThresholdKm));

		GeoDiag::Line(FString::Printf(TEXT("Origine           : %s"),
			*Georeference->GetOriginCoordinate().ToDisplayString()));

		// --- 2. In che regime di precisione siamo?
		double CameraDistanceKm = 0.0;
		double CameraUlpUu = 0.0;
		FVector ViewLocation = FVector::ZeroVector;
		const bool bHasView = Georeference->GetActiveViewLocation(ViewLocation);

		if (bHasView)
		{
			CameraDistanceKm = Snapshot.DistanceFromOriginMeters(ViewLocation) / 1000.0;
			CameraUlpUu = GeoDiag::FloatUlpAt(ViewLocation.GetAbsMax());

			GeoDiag::Line(FString::Printf(TEXT("Camera (unreal)   : %.0f, %.0f, %.0f uu"),
				ViewLocation.X, ViewLocation.Y, ViewLocation.Z));
			GeoDiag::Line(FString::Printf(TEXT("Dist. dall'origine: %.3f km"), CameraDistanceKm),
				CameraDistanceKm > ThresholdKm ? FColor::Red : FColor::Green);
			GeoDiag::Line(FString::Printf(TEXT("ULP float qui     : %.4f uu  (%.2f mm)"),
				CameraUlpUu, CameraUlpUu * GeoWorld::Units::UuToMeters * 1000.0),
				CameraUlpUu > 1.0 ? FColor::Red : FColor::Green);
		}
		else
		{
			GeoDiag::Line(TEXT("Camera            : NON TROVATA"), FColor::Red);
		}

		// --- 3. Dove stanno i marker?
		int32 MarkerCount = 0;
		double WorstMarkerUlpUu = 0.0;
		for (TActorIterator<AGeoMarkerActor> It(World); It; ++It)
		{
			const FVector Location = It->GetActorLocation();
			const double Ulp = GeoDiag::FloatUlpAt(Location.GetAbsMax());
			WorstMarkerUlpUu = FMath::Max(WorstMarkerUlpUu, Ulp);

			GeoDiag::Line(FString::Printf(TEXT("  marker %-16s %8.1f km dall'origine, ULP %.3f uu"),
				*It->Label,
				Snapshot.DistanceFromOriginMeters(Location) / 1000.0,
				Ulp));
			++MarkerCount;
		}
		if (MarkerCount == 0)
		{
			GeoDiag::Line(TEXT("  (nessun marker: lancia geo.SpawnMarkers)"), FColor::Yellow);
		}

		// --- 4. Antialiasing
		const int32 AntiAliasingMethod = GeoDiag::GetCVarInt(TEXT("r.AntiAliasingMethod"), -1);
		const bool bTemporalAA = (AntiAliasingMethod == 2 || AntiAliasingMethod == 4);
		GeoDiag::Line(FString::Printf(TEXT("Antialiasing      : %d (%s)"),
			AntiAliasingMethod, GeoDiag::AntiAliasingName(AntiAliasingMethod)),
			bTemporalAA ? FColor::Yellow : FColor::White);

		// --- 5. Verdetto
		GeoDiag::Line(TEXT("------------------ verdetto ------------------"), FColor::Cyan);

		if (TickCount == 0)
		{
			GeoDiag::Line(TEXT("CAUSA 1: il Tick del subsystem non viene mai chiamato."), FColor::Red);
			GeoDiag::Line(TEXT("  Il rebasing non puo' partire e la camera resta a coordinate enormi."), FColor::Red);
		}
		else if (bHasView && CameraDistanceKm > ThresholdKm * 1.1)
		{
			GeoDiag::Line(TEXT("CAUSA 2: il tick gira ma il rebase non sta scattando."), FColor::Red);
			GeoDiag::Line(FString::Printf(
				TEXT("  Camera a %.1f km con soglia %.1f km. Prova: geo.Rebase"),
				CameraDistanceKm, ThresholdKm), FColor::Red);
		}
		else if (CameraUlpUu > 1.0 || WorstMarkerUlpUu > 1.0)
		{
			GeoDiag::Line(TEXT("CAUSA 2b: coordinate troppo grandi per un float."), FColor::Yellow);
			GeoDiag::Line(FString::Printf(
				TEXT("  ULP fino a %.2f uu: abbassa la soglia con geo.RebaseThreshold 2"),
				FMath::Max(CameraUlpUu, WorstMarkerUlpUu)), FColor::Yellow);
		}
		else if (bTemporalAA)
		{
			GeoDiag::Line(TEXT("Le coordinate sono PICCOLE e corrette: il jitter non e' di precisione."), FColor::Green);
			GeoDiag::Line(TEXT("CAUSA 3 probabile: antialiasing temporale (TSR/TAA)."), FColor::Yellow);
			GeoDiag::Line(TEXT("  Verifica in 5 secondi:  r.AntiAliasingMethod 0"), FColor::Yellow);
			GeoDiag::Line(TEXT("  Se il tremolio sparisce, era quello e NON la geodesia."), FColor::Yellow);
		}
		else
		{
			GeoDiag::Line(TEXT("Coordinate piccole e antialiasing non temporale:"), FColor::Green);
			GeoDiag::Line(TEXT("  il jitter non e' spiegato da nessuna delle cause note. Segnalalo."), FColor::Yellow);
		}

		GeoDiag::Line(TEXT("=========================================="), FColor::Cyan);
	}));

// ============================================================================
//  FASE 4 -- comandi del quadtree e della selezione LOD
// ============================================================================

namespace GeoLodConsole
{
	static UGeoQuadtreeSubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoQuadtreeSubsystem>() : nullptr;
	}

	static void Report(const FString& Message, const FColor& Colour = FColor::Cyan)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Message);
		if (GEngine) { GEngine->AddOnScreenDebugMessage(-1, 10.0f, Colour, Message); }
	}
}

// --- geo.Lod.Enable ---------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodEnableCommand(
	TEXT("geo.Lod.Enable"),
	TEXT("geo.Lod.Enable <0|1> - attiva la selezione LOD per frame."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }

		const bool bEnabled = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0)
		                                        : !Quadtree->IsEnabled();
		Quadtree->SetEnabled(bEnabled);
		GeoLodConsole::Report(FString::Printf(TEXT("Selezione LOD: %s"),
			bEnabled ? TEXT("ON") : TEXT("OFF")));
	}));

// --- geo.Lod.Error ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodErrorCommand(
	TEXT("geo.Lod.Error"),
	TEXT("geo.Lod.Error <pixel> - errore su schermo tollerato. Piu' basso = piu' dettaglio."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }

		if (Args.Num() >= 1) { Quadtree->SetMaxScreenSpaceError(FCString::Atod(*Args[0])); }
		GeoLodConsole::Report(FString::Printf(
			TEXT("Soglia errore su schermo: %.2f px  (dimezzarla quadruplica le tile)"),
			Quadtree->GetMaxScreenSpaceError()));
	}));

// --- geo.Lod.Freeze ---------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodFreezeCommand(
	TEXT("geo.Lod.Freeze"),
	TEXT("geo.Lod.Freeze <0|1> - congela la vista usata dal LOD e lascia muovere la camera."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }

		const bool bFrozen = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0)
		                                       : !Quadtree->IsFrozen();
		Quadtree->SetFrozen(bFrozen);

		// Congelare e poi allontanarsi e' il modo per VEDERE da fuori cosa il
		// culling ha scartato: la selezione resta quella di prima, ma ora la si
		// guarda dall'esterno.
		GeoLodConsole::Report(FString::Printf(
			TEXT("Vista del LOD: %s.%s"),
			bFrozen ? TEXT("CONGELATA") : TEXT("libera"),
			bFrozen ? TEXT(" Allontanati per vedere da fuori cosa e' stato scelto.") : TEXT("")));
	}));

// --- geo.Lod.Debug / geo.Lod.Draw -------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodDebugCommand(
	TEXT("geo.Lod.Debug"),
	TEXT("geo.Lod.Debug <0|1> - overlay con le statistiche di selezione."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }
		const bool bEnabled = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0)
		                                        : !Quadtree->IsDebugOverlayEnabled();
		Quadtree->SetDebugOverlayEnabled(bEnabled);
		if (!bEnabled && GEngine) { GEngine->ClearOnScreenDebugMessages(); }
		GeoLodConsole::Report(FString::Printf(TEXT("Overlay LOD: %s"),
			bEnabled ? TEXT("ON") : TEXT("OFF")));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLodDrawCommand(
	TEXT("geo.Lod.Draw"),
	TEXT("geo.Lod.Draw <0|1> - disegna la tassellatura scelta, un colore per livello."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }
		const bool bEnabled = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0)
		                                        : !Quadtree->IsDebugDrawEnabled();
		Quadtree->SetDebugDrawEnabled(bEnabled);
		GeoLodConsole::Report(FString::Printf(TEXT("Disegno della tassellatura: %s"),
			bEnabled ? TEXT("ON") : TEXT("OFF")));
	}));

// --- geo.Lod.Stats ----------------------------------------------------------
static FAutoConsoleCommandWithWorld GeoLodStatsCommand(
	TEXT("geo.Lod.Stats"),
	TEXT("Statistiche dell'ultima selezione."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }

		const FGeoQuadtreeStats Stats = Quadtree->GetStats();
		GeoLodConsole::Report(FString::Printf(TEXT("Soglia / peggiore : %.1f / %.1f px"),
			Stats.SogliaErrorePx, Stats.ErrorePeggiorePx));
		GeoLodConsole::Report(FString::Printf(TEXT("Tile disegnate    : %d   livelli %d..%d"),
			Stats.TileDisegnate, Stats.LivelloMinimo, Stats.LivelloMassimo));
		GeoLodConsole::Report(FString::Printf(TEXT("Da caricare       : %d"), Stats.TileRichieste));
		GeoLodConsole::Report(FString::Printf(TEXT("Nodi visitati     : %d"), Stats.NodiVisitati));
		GeoLodConsole::Report(FString::Printf(TEXT("  scartati frustum: %d"), Stats.ScartateFrustum));
		GeoLodConsole::Report(FString::Printf(TEXT("  scartati orizzonte: %d"), Stats.ScartateOrizzonte));
		GeoLodConsole::Report(FString::Printf(TEXT("  inesistenti     : %d"), Stats.ScartateAssenti));
		GeoLodConsole::Report(FString::Printf(TEXT("Tempo selezione   : %.3f ms"), Stats.TempoSelezioneMs));
		GeoLodConsole::Report(FString::Printf(TEXT("Modo              : %s"),
			Stats.VistaIndipendente ? TEXT("vista-indipendente") : TEXT("classico (frustum)")));
		GeoLodConsole::Report(FString::Printf(TEXT("Velocita' stimata : %.1f m/s   teletrasporti %d"),
			Stats.VelocitaMs, Stats.Teletrasporti));
		GeoLodConsole::Report(FString::Printf(TEXT("Piano adesso      : %d (quote in RAM %d)"),
			Stats.PianoAdesso, Stats.InRamAdesso));
		GeoLodConsole::Report(FString::Printf(TEXT("Piano previste    : %d (quote in RAM %d)"),
			Stats.PianoPreviste, Stats.InRamPreviste));
		GeoLodConsole::Report(FString::Printf(TEXT("Piano sicurezza   : %d (quote in RAM %d)"),
			Stats.PianoSicurezza, Stats.InRamSicurezza));
		GeoLodConsole::Report(FString::Printf(TEXT("Tempo piano       : %.3f ms (ogni 0.25 s)"), Stats.TempoPianoMs));
	}));

// --- geo.Lod.Demo -----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodDemoCommand(
	TEXT("geo.Lod.Demo"),
	TEXT("geo.Lod.Demo <cartella> - apre un dataset, ci si posiziona sopra e accende tutto."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		UGeoTileStreamingSubsystem* Streaming = World ? World->GetSubsystem<UGeoTileStreamingSubsystem>() : nullptr;
		UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		if (!Quadtree || !Streaming || !Georeference) { return; }

		if (Args.Num() < 1 && !Streaming->IsDatasetOpen())
		{
			GeoLodConsole::Report(TEXT("Uso: geo.Lod.Demo <cartella del dataset>"), FColor::Red);
			return;
		}

		if (Args.Num() >= 1)
		{
			FString Error;
			if (!Streaming->OpenDataset(Args[0], Error))
			{
				GeoLodConsole::Report(FString::Printf(TEXT("Errore: %s"), *Error), FColor::Red);
				return;
			}
		}

		const FGeoTileDataset& Dataset = Streaming->GetDataset();
		double West, South, East, North;
		Dataset.GetBoundingBox(West, South, East, North);

		// Quota da cui si inquadra tutto il dataset: senza, si resta lontani e
		// non si vede niente, oppure si finisce dentro il terreno.
		const double SpanDeg = FMath::Max(North - South, East - West);
		const double Altitude = FMath::Max(5000.0, SpanDeg * 111000.0);

		Georeference->TeleportViewTo(GeoWorld::Core::FGeodetic::FromDegrees(
			(South + North) * 0.5, (West + East) * 0.5, Altitude));

		Quadtree->SetEnabled(true);
		Quadtree->SetDebugOverlayEnabled(true);
		Quadtree->SetDebugDrawEnabled(true);

		GeoLodConsole::Report(FString::Printf(
			TEXT("LOD attivo su '%s'. Quota %.0f m, soglia %.1f px."),
			*Dataset.GetDatasetName(), Altitude, Quadtree->GetMaxScreenSpaceError()));
		GeoLodConsole::Report(TEXT("Scendi di quota: le tile devono suddividersi da sole."));
		GeoLodConsole::Report(TEXT("Prova geo.Lod.Error 1 (piu' dettaglio) e geo.Lod.Freeze 1."));
	}));

// ============================================================================
//  FASE 5 -- comandi del terreno
// ============================================================================

namespace GeoTerrainConsole
{
	static UGeoTerrainSubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoTerrainSubsystem>() : nullptr;
	}

	static void Report(const FString& Message, const FColor& Colour = FColor::Cyan)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Message);
		if (GEngine) { GEngine->AddOnScreenDebugMessage(-1, 10.0f, Colour, Message); }
	}

	template <typename SetterType, typename GetterType>
	static void Toggle(const TArray<FString>& Args, UWorld* World, const TCHAR* Label,
	                   SetterType Setter, GetterType Getter)
	{
		UGeoTerrainSubsystem* Terrain = Get(World);
		if (!Terrain) { return; }
		const bool bWas = Getter(Terrain);
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !bWas;
		Setter(Terrain, bValue);

		// PERCHE' QUESTO RAMO ESISTE: "geo.Terrain.FlipWinding 1" su un valore
		// gia' a 1 non fa NIENTE, perche' il setter esce subito se il valore non
		// cambia -- e la geometria non viene ricostruita. La prima versione
		// rispondeva comunque "Orientamento invertito: ON", cioe' dava per fatto
		// qualcosa che non era successo, ed e' costato un giro intero di
		// diagnosi. Un comando che non ha cambiato niente deve dirlo.
		if (bValue == bWas)
		{
			Report(FString::Printf(
				TEXT("%s: era GIA' %s, nessun cambiamento (per invertirlo: %s)"),
				Label, bValue ? TEXT("ON") : TEXT("OFF"), bValue ? TEXT("0") : TEXT("1")),
				FColor::Yellow);
			return;
		}
		Report(FString::Printf(TEXT("%s: %s (era %s)"), Label,
			bValue ? TEXT("ON") : TEXT("OFF"), bWas ? TEXT("ON") : TEXT("OFF")));
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoTerrainEnableCommand(
	TEXT("geo.Terrain.Enable"),
	TEXT("geo.Terrain.Enable <0|1> - costruisce la geometria delle tile selezionate."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoTerrainConsole::Toggle(Args, World, TEXT("Terreno"),
			[](UGeoTerrainSubsystem* T, bool b) { T->SetEnabled(b); },
			[](UGeoTerrainSubsystem* T) { return T->IsEnabled(); });
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoTerrainWireframeCommand(
	TEXT("geo.Terrain.Wireframe"),
	TEXT("geo.Terrain.Wireframe <0|1> - mostra il reticolo dei triangoli. Costa: lascialo spento per misurare."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoTerrainConsole::Toggle(Args, World, TEXT("Wireframe"),
			[](UGeoTerrainSubsystem* T, bool b) { T->SetWireframe(b); },
			[](UGeoTerrainSubsystem* T) { return T->IsWireframe(); });
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoTerrainSkirtCommand(
	TEXT("geo.Terrain.Skirt"),
	TEXT("geo.Terrain.Skirt <0|1> - gonne ai bordi. Spegnile per VEDERE le crepe."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoTerrainConsole::Toggle(Args, World, TEXT("Gonne"),
			[](UGeoTerrainSubsystem* T, bool b) { T->SetSkirtEnabled(b); },
			[](UGeoTerrainSubsystem* T) { return T->IsSkirtEnabled(); });
		GeoTerrainConsole::Report(
			TEXT("  (spente, le crepe fra livelli diversi diventano visibili: e' la prova"), FColor::White);
		GeoTerrainConsole::Report(
			TEXT("   che le gonne servono, e che servono SOLO fra livelli diversi)"), FColor::White);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoTerrainFlipCommand(
	TEXT("geo.Terrain.FlipWinding"),
	TEXT("geo.Terrain.FlipWinding <0|1> - inverte l'orientamento dei triangoli."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoTerrainConsole::Toggle(Args, World, TEXT("Orientamento invertito"),
			[](UGeoTerrainSubsystem* T, bool b) { T->SetFlipWinding(b); },
			[](UGeoTerrainSubsystem* T) { return T->IsFlipWinding(); });
		GeoTerrainConsole::Report(
			TEXT("  (usalo se il terreno e' invisibile dall'alto e visibile da sotto)"), FColor::White);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoTerrainBudgetCommand(
	TEXT("geo.Terrain.Budget"),
	TEXT("geo.Terrain.Budget <N> - mesh CONSEGNATE al renderer per frame (la costruzione e' su thread)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		if (!Terrain) { return; }
		if (Args.Num() >= 1) { Terrain->SetMaxTilesPerFrame(FCString::Atoi(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Budget: %d tile per frame (alzandolo il terreno si riempie prima, ma puo' scattare)"),
			Terrain->GetMaxTilesPerFrame()));
	}));

static FAutoConsoleCommandWithWorld GeoTerrainStatsCommand(
	TEXT("geo.Terrain.Stats"),
	TEXT("Statistiche della geometria."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		if (!Terrain) { return; }
		const FGeoTerrainStats Stats = Terrain->GetStats();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Provider     : %s"), *Terrain->GetProviderName()));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Tile con mesh: %d   triangoli %d"),
			Stats.TileConGeometria, Stats.TriangoliTotali));
		GeoTerrainConsole::Report(FString::Printf(TEXT("  a schermo %d, nascoste %d, budget %d"),
			Stats.MeshVisibili, Stats.MeshNascoste, Terrain->GetMeshBudget()));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Pronte adesso: %d / %d   previste %d / %d%s"),
			Stats.PronteAdesso, Stats.PianoAdesso, Stats.ProntePreviste, Stats.PianoPreviste,
			Stats.InRiscaldamento ? TEXT("   [RISCALDAMENTO]") : TEXT("")));
		GeoTerrainConsole::Report(FString::Printf(TEXT("In attesa    : %d"), Stats.TileInAttesa));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Costruzione  : %.2f ms per tile"),
			Stats.TempoCostruzioneMediaMs));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Rebase gestiti: %d  (nessun vertice rigenerato)"),
			Stats.Rebase));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoTerrainBoxesCommand(
	TEXT("geo.Terrain.Boxes"),
	TEXT("geo.Terrain.Boxes <0|1> - scatole di debug sui bounds delle tile."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoTerrainConsole::Toggle(Args, World, TEXT("Scatole sui bounds"),
			[](UGeoTerrainSubsystem* T, bool b) { T->SetDrawBounds(b); },
			[](UGeoTerrainSubsystem* T) { return T->IsDrawBounds(); });
		GeoTerrainConsole::Report(
			TEXT("  (linee di debug: non passano per il materiale e non vengono nebbiate."), FColor::White);
		GeoTerrainConsole::Report(
			TEXT("   Se vedi le scatole ma non il terreno, la geometria e' al posto giusto)"), FColor::White);
	}));

// =============================================================================
//  ORTOFOTO (Fase 6)
// =============================================================================
namespace GeoImageryConsole
{
	static UGeoImagerySubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoImagerySubsystem>() : nullptr;
	}

	static UGeoImageryStreamingSubsystem* GetStreaming(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoImageryStreamingSubsystem>() : nullptr;
	}

	template <typename SetterType, typename GetterType>
	static void Toggle(const TArray<FString>& Args, UWorld* World, const TCHAR* Label,
	                   SetterType Setter, GetterType Getter)
	{
		UGeoImagerySubsystem* Imagery = Get(World);
		if (!Imagery) { return; }

		const bool bWas = Getter(Imagery);
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !bWas;
		Setter(Imagery, bValue);

		if (bValue == bWas)
		{
			GeoTerrainConsole::Report(FString::Printf(
				TEXT("%s: era GIA' %s, nessun cambiamento (per invertirlo: %s)"),
				Label, bValue ? TEXT("ON") : TEXT("OFF"), bValue ? TEXT("0") : TEXT("1")),
				FColor::Yellow);
			return;
		}
		GeoTerrainConsole::Report(FString::Printf(TEXT("%s: %s (era %s)"), Label,
			bValue ? TEXT("ON") : TEXT("OFF"), bWas ? TEXT("ON") : TEXT("OFF")));
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoImageryOpenCommand(
	TEXT("geo.Imagery.Open"),
	TEXT("geo.Imagery.Open <cartella> - apre un dataset di ortofoto."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		UGeoImageryStreamingSubsystem* Streaming = GeoImageryConsole::GetStreaming(World);
		if (!Streaming) { return; }

		if (Args.Num() < 1)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Imagery.Open <cartella del dataset>"), FColor::Red);
			return;
		}

		FString Error;
		if (!Streaming->OpenDataset(Args[0], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Errore: %s"), *Error), FColor::Red);
			return;
		}

		const FGeoImageryDataset& Dataset = Streaming->GetDataset();
		double West, South, East, North;
		Dataset.GetBoundingBox(West, South, East, North);

		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Ortofoto '%s': livelli %d..%d, %lld tile indicizzate"),
			*Dataset.GetDatasetName(), Dataset.GetMinLevel(), Dataset.GetMaxLevel(),
			static_cast<long long>(Dataset.GetIndexedTileCount())));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Area: ovest %.4f  sud %.4f  est %.4f  nord %.4f"), West, South, East, North));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoImageryEnableCommand(
	TEXT("geo.Imagery.Enable"),
	TEXT("geo.Imagery.Enable <0|1> - veste il terreno con le ortofoto."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoImageryConsole::Toggle(Args, World, TEXT("Drappeggio"),
			[](UGeoImagerySubsystem* I, bool b) { I->SetEnabled(b); },
			[](UGeoImagerySubsystem* I) { return I->IsEnabled(); });
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoImageryCheckerCommand(
	TEXT("geo.Imagery.Checker"),
	TEXT("geo.Imagery.Checker <0|1> - scacchiera al posto delle foto: mostra le UV."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoImageryConsole::Toggle(Args, World, TEXT("Scacchiera"),
			[](UGeoImagerySubsystem* I, bool b) { I->SetCheckerboard(b); },
			[](UGeoImagerySubsystem* I) { return I->IsCheckerboard(); });
		GeoTerrainConsole::Report(
			TEXT("  (il bordo rosso di ogni tile deve combaciare con quello della vicina:"), FColor::White);
		GeoTerrainConsole::Report(
			TEXT("   se si vede doppio o sfalsato, il problema e' nelle UV)"), FColor::White);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoImageryDebugCommand(
	TEXT("geo.Imagery.Debug"),
	TEXT("geo.Imagery.Debug <0|1> - overlay con le statistiche del drappeggio."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoImageryConsole::Toggle(Args, World, TEXT("Overlay ortofoto"),
			[](UGeoImagerySubsystem* I, bool b) { I->SetDebugOverlayEnabled(b); },
			[](UGeoImagerySubsystem* I) { return I->IsDebugOverlayEnabled(); });
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoImageryBudgetCommand(
	TEXT("geo.Imagery.Budget"),
	TEXT("geo.Imagery.Budget <N> - texture create per frame (default 4)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoImagerySubsystem* Imagery = GeoImageryConsole::Get(World);
		if (!Imagery) { return; }
		if (Args.Num() >= 1) { Imagery->SetMaxTexturesPerFrame(FCString::Atoi(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Budget: %d texture per frame"), Imagery->GetMaxTexturesPerFrame()));
	}));

static FAutoConsoleCommandWithWorld GeoImageryStatsCommand(
	TEXT("geo.Imagery.Stats"),
	TEXT("Statistiche del drappeggio e dello streaming delle ortofoto."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoImagerySubsystem* Imagery = GeoImageryConsole::Get(World);
		UGeoImageryStreamingSubsystem* Streaming = GeoImageryConsole::GetStreaming(World);
		if (!Imagery || !Streaming) { return; }

		const FGeoImageryStats Stats = Imagery->GetStats();
		const FGeoImageryStreamingStats StreamStats = Streaming->GetStats();

		GeoTerrainConsole::Report(TEXT("--- Ortofoto ---"));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Tile vestite : %d   senza immagine %d   con immagine grossolana %d"),
			Stats.TileVestite, Stats.TileSenzaImmagine, Stats.TileConImmagineGrossolana));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Livelli usati: %d..%d"), Stats.LivelloImmagineMin, Stats.LivelloImmagineMax));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Texture      : %d in memoria video (%.1f MB)"),
			Stats.TextureInMemoria, Stats.MemoriaTextureMB));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Cache        : %d tile, %.1f/%.0f MB, hit rate %.0f%%"),
			StreamStats.TileResidenti, StreamStats.MemoriaMB, StreamStats.BudgetMB,
			StreamStats.HitRate * 100.0f));   // non-unita: frazione -> percentuale
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Per tile     : lettura %.2f ms, decodifica %.2f ms   (errori: %d)"),
			StreamStats.TempoMedioCaricamentoMs, StreamStats.TempoMedioDecodificaMs,
			StreamStats.ErroriDiCaricamento));
	}));

// --- geo.Imagery.Demo -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoImageryDemoCommand(
	TEXT("geo.Imagery.Demo"),
	TEXT("geo.Imagery.Demo <cartella_terreno> <cartella_ortofoto> - apre tutto e accende."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		UGeoImagerySubsystem* Imagery = GeoImageryConsole::Get(World);
		UGeoImageryStreamingSubsystem* ImageStreaming = GeoImageryConsole::GetStreaming(World);
		UGeoTileStreamingSubsystem* Heights = World ? World->GetSubsystem<UGeoTileStreamingSubsystem>() : nullptr;
		UGeoQuadtreeSubsystem* Quadtree = World ? World->GetSubsystem<UGeoQuadtreeSubsystem>() : nullptr;
		UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		if (!Terrain || !Imagery || !ImageStreaming || !Heights || !Quadtree || !Georeference) { return; }

		if (Args.Num() < 2)
		{
			GeoTerrainConsole::Report(
				TEXT("Uso: geo.Imagery.Demo <cartella del terreno> <cartella delle ortofoto>"), FColor::Red);
			return;
		}

		FString Error;
		if (!Heights->OpenDataset(Args[0], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Terreno: %s"), *Error), FColor::Red);
			return;
		}
		if (!ImageStreaming->OpenDataset(Args[1], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Ortofoto: %s"), *Error), FColor::Red);
			return;
		}

		const FGeoTileDataset& TerrainDataset = Heights->GetDataset();
		double West, South, East, North;
		TerrainDataset.GetBoundingBox(West, South, East, North);

		Georeference->TeleportViewTo(GeoWorld::Core::FGeodetic::FromDegrees(
			(South + North) * 0.5, (West + East) * 0.5, 6000.0));

		Quadtree->SetEnabled(true);
		Terrain->SetEnabled(true);
		// Qui il wireframe si SPEGNE, al contrario di geo.Terrain.Demo: con
		// un'ortofoto addosso il terreno non si confonde piu' con il cielo, e il
		// reticolo coprirebbe proprio quello che si e' venuti a vedere.
		Terrain->SetWireframe(false);
		Imagery->SetEnabled(true);
		Imagery->SetDebugOverlayEnabled(true);

		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Terreno '%s' vestito con '%s'. Quota 6 km."),
			*TerrainDataset.GetDatasetName(), *ImageStreaming->GetDataset().GetDatasetName()));
		GeoTerrainConsole::Report(TEXT("Per vedere le UV: geo.Imagery.Checker 1"));
		GeoTerrainConsole::Report(TEXT("Se resta grigio: serve il materiale, geo.Imagery.CreateMaterial"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLodMarginCommand(
	TEXT("geo.Lod.Margin"),
	TEXT("geo.Lod.Margin <fattore> - allarga il frustum per caricare PRIMA le tile ai bordi."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = World ? World->GetSubsystem<UGeoQuadtreeSubsystem>() : nullptr;
		if (!Quadtree) { return; }

		if (Args.Num() >= 1) { Quadtree->SetFrustumMargin(FCString::Atod(*Args[0])); }

		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Margine del frustum: %.2f  (1.0 = esatto, nessun precaricamento)"),
			Quadtree->GetFrustumMargin()));
		GeoTerrainConsole::Report(
			TEXT("  Con 1.0 le tile vengono chieste quando sono GIA' visibili, e"), FColor::White);
		GeoTerrainConsole::Report(
			TEXT("  ruotando la camera il bordo resta vuoto finche' non arrivano."), FColor::White);
		if (Quadtree->IsViewIndependent())
		{
			GeoTerrainConsole::Report(
				TEXT("  NOTA: in modo vista-indipendente il margine non ha effetto (geo.Lod.ViewIndependent 0)."),
				FColor::Yellow);
		}
	}));

// ============================================================================
//  RESIDENZA -- cosa tenere pronto, in base a posizione e velocita'
//  (docs/residenza-design.md)
// ============================================================================

// --- geo.Lod.ViewIndependent ------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodViewIndependentCommand(
	TEXT("geo.Lod.ViewIndependent"),
	TEXT("geo.Lod.ViewIndependent <0|1> - 1: si disegna tutto attorno, il frustum lo fa Unreal. 0: modo classico."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Quadtree->IsViewIndependent();
		Quadtree->SetViewIndependent(bValue);
		GeoTerrainConsole::Report(bValue
			? FString(TEXT("Selezione VISTA-INDIPENDENTE: girare la camera non cambia le tile."))
			: FString(TEXT("Selezione CLASSICA (Fase 4): solo cio' che sta nel frustum allargato.")));
		if (!bValue)
		{
			GeoTerrainConsole::Report(
				TEXT("  Gira la camera in fretta: il bordo che entra e' quello appena chiesto."), FColor::White);
		}
	}));

// --- geo.Lod.Prefetch -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodPrefetchCommand(
	TEXT("geo.Lod.Prefetch"),
	TEXT("geo.Lod.Prefetch <0|1> - precarica le tile dove la camera sta andando, e un anello di sicurezza."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Quadtree->IsPrefetchEnabled();
		Quadtree->SetPrefetchEnabled(bValue);
		GeoTerrainConsole::Report(FString::Printf(TEXT("Precaricamento: %s"), bValue ? TEXT("ON") : TEXT("OFF")));
	}));

// --- geo.Lod.Lookahead ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodLookaheadCommand(
	TEXT("geo.Lod.Lookahead"),
	TEXT("geo.Lod.Lookahead <secondi> - quanto avanti prevedere la posizione (default 12)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }
		if (Args.Num() >= 1) { Quadtree->SetLookaheadSeconds(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Previsione: %.1f s  (a %.0f m/s sono %.1f km davanti)"),
			Quadtree->GetLookaheadSeconds(), Quadtree->GetStats().VelocitaMs,
			Quadtree->GetLookaheadSeconds() * Quadtree->GetStats().VelocitaMs / 1000.0));
	}));

// --- geo.Lod.Safety ---------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodSafetyCommand(
	TEXT("geo.Lod.Safety"),
	TEXT("geo.Lod.Safety <fattore> - anello di sicurezza in RAM: 0.5 = un livello piu' fine tutto attorno, 0 = spento."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }
		if (Args.Num() >= 1) { Quadtree->SetSafetyFactor(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Anello di sicurezza: fattore %.2f%s"), Quadtree->GetSafetyFactor(),
			Quadtree->GetSafetyFactor() > 0.0 ? TEXT("  (piu' basso = anello piu' largo e fine)") : TEXT("  SPENTO")));
	}));

// --- geo.Terrain.MeshBudget -------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoTerrainMeshBudgetCommand(
	TEXT("geo.Terrain.MeshBudget"),
	TEXT("geo.Terrain.MeshBudget <N> - mesh da tenere costruite in tutto, visibili + nascoste (default in base alla RAM)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		if (!Terrain) { return; }
		if (Args.Num() >= 1) { Terrain->SetMeshBudget(FCString::Atoi(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Budget mesh: %d  (oltre, si buttano le nascoste che il piano non vuole piu')"),
			Terrain->GetMeshBudget()));
	}));

// --- geo.Terrain.Shadows ----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoTerrainShadowsCommand(
	TEXT("geo.Terrain.Shadows"),
	TEXT("geo.Terrain.Shadows <0|1> - ombre proiettate dal terreno (default 0: le foto le hanno gia', e costano molto)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoTerrainConsole::Toggle(Args, World, TEXT("Ombre del terreno"),
			[](UGeoTerrainSubsystem* T, bool b) { T->SetCastShadows(b); },
			[](UGeoTerrainSubsystem* T) { return T->IsCastingShadows(); });
		GeoTerrainConsole::Report(
			TEXT("  (accese costano: centinaia di mesh non Nanite ridisegnate nelle mappe d'ombra)"), FColor::White);
	}));

// --- geo.Terrain.Debug ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoTerrainDebugCommand(
	TEXT("geo.Terrain.Debug"),
	TEXT("geo.Terrain.Debug <0|1> - overlay del terreno: mesh, triangoli, costruzione, transizioni."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoTerrainConsole::Toggle(Args, World, TEXT("Overlay del terreno"),
			[](UGeoTerrainSubsystem* T, bool b) { T->SetDebugOverlayEnabled(b); },
			[](UGeoTerrainSubsystem* T) { return T->IsDebugOverlayEnabled(); });
	}));

// --- geo.Terrain.Morph ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoTerrainMorphCommand(
	TEXT("geo.Terrain.Morph"),
	TEXT("geo.Terrain.Morph <secondi> - quando una tile si affina, quanto ci mette a passare dalla forma e dalla foto del padre alle proprie (default 0.6, 0 = di colpo)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		if (!Terrain) { return; }
		if (Args.Num() >= 1) { Terrain->SetTransitionSeconds(FCString::Atof(*Args[0])); }
		if (Terrain->GetTransitionSeconds() > 0.0f)
		{
			GeoTerrainConsole::Report(FString::Printf(
				TEXT("Transizioni: %.2f s (forma, luce e foto del padre -> proprie)"), Terrain->GetTransitionSeconds()));
		}
		else
		{
			GeoTerrainConsole::Report(TEXT("Transizioni SPENTE: le tile cambiano di colpo (per confrontare)"));
		}
	}));

// --- geo.Terrain.Threads ----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoTerrainThreadsCommand(
	TEXT("geo.Terrain.Threads"),
	TEXT("geo.Terrain.Threads <N> - mesh in costruzione contemporanea sui thread di lavoro (default 6)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		if (!Terrain) { return; }
		if (Args.Num() >= 1) { Terrain->SetBuildsInFlight(FCString::Atoi(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Costruzioni in parallelo: %d (il doppio in riscaldamento)"), Terrain->GetBuildsInFlight()));
	}));

// --- geo.Lod.OutOfView ------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoLodOutOfViewCommand(
	TEXT("geo.Lod.OutOfView"),
	TEXT("geo.Lod.OutOfView <fattore> - meno dettaglio fuori dalla vista: 1 = uguale ovunque, 4 = default."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		if (!Quadtree) { return; }
		if (Args.Num() >= 1) { Quadtree->SetOutOfViewErrorFactor(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Fuori dalla vista: errore tollerato x%.1f  (1 = tutto uguale, costa ~3 volte la memoria)"),
			Quadtree->GetOutOfViewErrorFactor()));
	}));

// --- geo.Terrain.MeshStep ---------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoTerrainMeshStepCommand(
	TEXT("geo.Terrain.MeshStep"),
	TEXT("geo.Terrain.MeshStep <1|2|4|8> - un post ogni N nella mesh di una tile (default 2)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		if (!Terrain) { return; }
		if (Args.Num() >= 1) { Terrain->SetMeshStep(FCString::Atoi(*Args[0])); }
		const int32 Step = Terrain->GetMeshStep();
		const int32 Cells = 128 / Step;
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Passo della mesh: %d  (%dx%d post, %d triangoli per tile; il LOD lo compensa)"),
			Step, Cells + 1, Cells + 1, Cells * Cells * 2));
	}));

// --- geo.Quality ------------------------------------------------------------
//
//  Un comando invece di sei. I due profili sono quelli misurati in
//  docs/prova-torino-2.md: sopra Torino a 3 km, "portatile" tiene ~2,5 milioni
//  di triangoli in memoria e ~1,5 a schermo; "workstation" circa il triplo.
static FAutoConsoleCommandWithWorldAndArgs GeoQualityCommand(
	TEXT("geo.Quality"),
	TEXT("geo.Quality <portatile|workstation> - imposta insieme soglia, dettaglio fuori vista, passo, budget."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoQuadtreeSubsystem* Quadtree = GeoLodConsole::Get(World);
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		if (!Quadtree || !Terrain) { return; }

		const FString Profile = (Args.Num() >= 1) ? Args[0].ToLower() : FString();
		if (Profile == TEXT("portatile"))
		{
			Quadtree->SetMaxScreenSpaceError(8.0);
			Quadtree->SetOutOfViewErrorFactor(4.0);
			Terrain->SetMeshStep(2);
			Terrain->SetMeshBudget(600);
			Terrain->SetBuildsInFlight(4);
			Terrain->SetWarmupTilesPerFrame(8);
			if (UGeoRoadsSubsystem* Roads = World->GetSubsystem<UGeoRoadsSubsystem>())
			{
				Roads->SetResolution(256, 512);
				Roads->SetVideoBudgetMB(384);
				Roads->Set3DLevels(1);
			}
		}
		else if (Profile == TEXT("workstation"))
		{
			Quadtree->SetMaxScreenSpaceError(4.0);
			Quadtree->SetOutOfViewErrorFactor(1.0);
			Terrain->SetMeshStep(2);
			Terrain->SetMeshBudget(3000);
			Terrain->SetBuildsInFlight(8);
			Terrain->SetWarmupTilesPerFrame(16);
			if (UGeoRoadsSubsystem* Roads = World->GetSubsystem<UGeoRoadsSubsystem>())
			{
				Roads->SetResolution(512, 1024);
				Roads->SetVideoBudgetMB(1536);
				Roads->Set3DLevels(2);
			}
		}
		else
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Quality portatile | workstation"), FColor::Yellow);
		}

		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Soglia %.0f px, fuori vista x%.0f, passo %d, budget %d mesh, %d costruzioni in parallelo"),
			Quadtree->GetMaxScreenSpaceError(), Quadtree->GetOutOfViewErrorFactor(),
			Terrain->GetMeshStep(), Terrain->GetMeshBudget(), Terrain->GetBuildsInFlight()));
	}));

// --- geo.Terrain.Warmup -----------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoTerrainWarmupCommand(
	TEXT("geo.Terrain.Warmup"),
	TEXT("geo.Terrain.Warmup <N> - mesh CONSEGNATE per frame durante il riscaldamento (dopo un salto, default 16). 0 = spento."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		if (!Terrain) { return; }
		if (Args.Num() >= 1) { Terrain->SetWarmupTilesPerFrame(FCString::Atoi(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Riscaldamento: %d mesh per frame%s"), Terrain->GetWarmupTilesPerFrame(),
			Terrain->GetWarmupTilesPerFrame() > 0
				? TEXT("  (il frame rallenta per poco, il terreno arriva tutto insieme)")
				: TEXT("  SPENTO: dopo un salto il terreno si riempie al ritmo normale")));
	}));

// --- geo.Terrain.Diag -------------------------------------------------------
//
//  "Disegna 108 tile e 3,5 milioni di triangoli, ma non vedo niente" e' un
//  sintomo che i contatori dell'overlay non sanno spiegare, perche' contavano
//  quello che IO avevo costruito e non quello che il RENDERER aveva ricevuto.
//  Questo comando stampa i numeri dell'altro lato: la mesh vera dentro il
//  componente, i suoi bounds, dove sta rispetto alla camera.
//
//  Come si legge il risultato:
//    triangoli 0            -> la mesh non e' arrivata al componente
//    raggio 0               -> bounds degeneri: il renderer scarta la primitiva
//    distanza enorme        -> la geometria e' altrove, problema di trasformazione
//    tutto sensato          -> la geometria c'e' ed e' al posto giusto: allora
//                              e' orientamento delle facce o materiale
static FAutoConsoleCommandWithWorld GeoTerrainDiagCommand(
	TEXT("geo.Terrain.Diag"),
	TEXT("Diagnosi: cosa il renderer ha davvero, e dove sta rispetto alla camera."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		UGeoreferenceSubsystem* Georeference =
			World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		if (!Terrain || !Georeference) { return; }

		const FGeoTerrainStats Stats = Terrain->GetStats();
		GeoTerrainConsole::Report(TEXT("--- geo.Terrain.Diag ---"));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Terreno %s   provider %s   tile %d"),
			Terrain->IsEnabled() ? TEXT("ON") : TEXT("OFF"),
			*Terrain->GetProviderName(), Stats.TileConGeometria));

		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Triangoli: costruiti %d, nel renderer %d"),
			Stats.TriangoliCostruiti, Stats.TriangoliTotali),
			Stats.TriangoliCostruiti == Stats.TriangoliTotali ? FColor::Green : FColor::Red);

		const FGeoreferenceSnapshot Snapshot = Georeference->GetSnapshot();

		UGeoreferenceSubsystem::FActiveViewInfo View;
		if (!Georeference->GetActiveViewInfo(View))
		{
			GeoTerrainConsole::Report(TEXT("Nessuna camera attiva: non posso dire dove guardi."), FColor::Red);
			return;
		}

		const GeoWorld::Core::FGeodetic CameraGeodetic = Snapshot.UnrealToGeodetic(View.Location);
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Camera: uu (%.0f, %.0f, %.0f)  =  lat %.4f  lon %.4f  quota %.0f m"),
			View.Location.X, View.Location.Y, View.Location.Z,
			CameraGeodetic.LatDeg(), CameraGeodetic.LonDeg(), CameraGeodetic.HeightM));

		const FVector Forward = View.Rotation.Vector();
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Sguardo: pitch %.1f  yaw %.1f   (pitch negativo = verso il basso)"),
			View.Rotation.Pitch, View.Rotation.Yaw));

		TArray<FGeoTerrainTileDiagnostic> Diagnostics;
		Terrain->GetTileDiagnostics(Diagnostics, 3);
		if (Diagnostics.Num() == 0)
		{
			GeoTerrainConsole::Report(TEXT("Nessun componente da ispezionare."), FColor::Red);
			return;
		}

		for (const FGeoTerrainTileDiagnostic& Tile : Diagnostics)
		{
			const FVector ToTile = Tile.WorldLocation - View.Location;
			const double DistanceKm = ToTile.Size() / GeoWorld::Units::MetersToUu / 1000.0;

			// Un valore vicino a +1 significa "davanti alla camera", vicino a -1
			// "dietro". Con la selezione vista-indipendente (default) le tile
			// dietro sono NORMALI: ci sono apposta, e il renderer non le disegna.
			// Solo in modo classico una tile dietro indicherebbe un frustum
			// della selezione sbagliato.
			const double Ahead = ToTile.IsNearlyZero()
				? 1.0 : FVector::DotProduct(ToTile.GetSafeNormal(), Forward);

			GeoTerrainConsole::Report(FString::Printf(
				TEXT("L%u (%u,%u): vertici %d  triangoli %d  raggio %.1f km"),
				Tile.Key.Level, Tile.Key.X, Tile.Key.Y,
				Tile.RealVertexCount, Tile.RealTriangleCount,
				Tile.BoundsRadiusUu / GeoWorld::Units::MetersToUu / 1000.0),
				Tile.RealTriangleCount > 0 ? FColor::Green : FColor::Red);

			GeoTerrainConsole::Report(FString::Printf(
				TEXT("      distanza %.1f km  davanti %.2f  %s  %s  materiale %s"),
				DistanceKm, Ahead,
				Tile.bRegistered ? TEXT("registrato") : TEXT("NON REGISTRATO"),
				Tile.bVisible ? TEXT("visibile") : TEXT("nascosto (pronto in anticipo)"),
				*Tile.MaterialName),
				Tile.bRegistered ? FColor::White : FColor::Red);
		}

		// Se i numeri sono sani, il problema non e' piu' "dove sta la geometria"
		// ma "perche' non la vedo", e sono domande diverse con strumenti diversi.
		GeoTerrainConsole::Report(TEXT("Numeri sani? Allora non e' la geometria. In quest'ordine:"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  viewmode wireframe   ignora materiali, luci e facce: se appare, e' ombreggiatura"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  geo.Terrain.Boxes 1  linee di debug, non nebbiate: se appaiono, la posizione e' giusta"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  r.Fog 0              a 20 km la nebbia di default sostituisce il terreno col cielo"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  r.SkyAtmosphere 0    come sopra, prospettiva aerea"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  geo.Terrain.FlipWinding 0/1  orientamento delle facce"), FColor::Yellow);
	}));

// =============================================================================
//  VOLO -- geo.Fly, geo.Fly.Speed
// =============================================================================
//
//  QUALE CAMERA STAI MUOVENDO. Nell'editor fuori dal Play la "camera" non e' un
//  attore: e' lo stato del viewport client, e si guida con i suoi comandi (tasto
//  destro + WASD, rotella per la velocita', o geo.ViewSpeed). Dentro il Play la
//  camera E' un attore, e allora si puo' sostituire con qualcosa di adatto alla
//  scala planetaria: e' quello che fa geo.Fly.
static FAutoConsoleCommandWithWorld GeoFlyCommand(
	TEXT("geo.Fly"),
	TEXT("Sostituisce la camera del Play con una che vola a velocita' proporzionale alla quota."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		if (!World) { return; }

		APlayerController* PlayerController = World->GetFirstPlayerController();
		if (!PlayerController)
		{
			GeoTerrainConsole::Report(
				TEXT("Nessun PlayerController: sei nel viewport dell'editor, non nel Play."), FColor::Yellow);
			GeoTerrainConsole::Report(
				TEXT("Li' la camera e' del viewport: usa tasto destro + WASD, e geo.ViewSpeed per la velocita'."));
			return;
		}

		// Si parte esattamente da dove si sta guardando: un teletrasporto
		// involontario a ogni geo.Fly sarebbe disorientante.
		FVector Location;
		FRotator Rotation;
		PlayerController->GetPlayerViewPoint(Location, Rotation);

		FActorSpawnParameters Parameters;
		Parameters.ObjectFlags |= RF_Transient;
		Parameters.SpawnCollisionHandlingOverride =
			ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		AGeoFlyPawn* Pawn = World->SpawnActor<AGeoFlyPawn>(
			AGeoFlyPawn::StaticClass(), Location, Rotation, Parameters);
		if (!Pawn)
		{
			GeoTerrainConsole::Report(TEXT("Non sono riuscito a creare la camera di volo."), FColor::Red);
			return;
		}

		// NOTA UE: Possess cambia il pawn controllato E il view target, quindi
		// non serve chiamare SetViewTarget separatamente. Il pawn precedente
		// resta nel livello: non lo distruggo perche' potrebbe essere il pawn
		// del gioco, e una camera di debug non ha il diritto di cancellarlo.
		PlayerController->Possess(Pawn);

		GeoTerrainConsole::Report(TEXT("Camera di volo attiva. WASD per muoverti, Q/E per salire e scendere."));
		GeoTerrainConsole::Report(TEXT("La velocita' segue la quota: mezza quota al secondo."));
		GeoTerrainConsole::Report(TEXT("Troppo veloce o troppo lenta: geo.Fly.Speed 0.3 / geo.Fly.Speed 3"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoFlySpeedCommand(
	TEXT("geo.Fly.Speed"),
	TEXT("geo.Fly.Speed <moltiplicatore> - scala la velocita' calcolata dalla quota."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* PlayerController = World ? World->GetFirstPlayerController() : nullptr;
		AGeoFlyPawn* Pawn = PlayerController ? Cast<AGeoFlyPawn>(PlayerController->GetPawn()) : nullptr;
		if (!Pawn)
		{
			GeoTerrainConsole::Report(TEXT("Nessuna camera di volo attiva: lancia prima geo.Fly."), FColor::Yellow);
			return;
		}

		if (Args.Num() >= 1) { Pawn->SetSpeedMultiplier(FCString::Atof(*Args[0])); }

		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Moltiplicatore x%.2f  ->  %.0f km/h alla quota attuale di %.0f m"),
			Pawn->GetSpeedMultiplier(), Pawn->GetCurrentSpeedKmh(), Pawn->GetCurrentHeightM()));
	}));

// --- geo.Terrain.Demo -------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoTerrainDemoCommand(
	TEXT("geo.Terrain.Demo"),
	TEXT("geo.Terrain.Demo <cartella> - apre un dataset e disegna il terreno."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		UGeoTileStreamingSubsystem* Streaming = World ? World->GetSubsystem<UGeoTileStreamingSubsystem>() : nullptr;
		UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		UGeoQuadtreeSubsystem* Quadtree = World ? World->GetSubsystem<UGeoQuadtreeSubsystem>() : nullptr;
		if (!Terrain || !Streaming || !Georeference || !Quadtree) { return; }

		if (Args.Num() >= 1)
		{
			FString Error;
			if (!Streaming->OpenDataset(Args[0], Error))
			{
				GeoTerrainConsole::Report(FString::Printf(TEXT("Errore: %s"), *Error), FColor::Red);
				return;
			}
		}
		else if (!Streaming->IsDatasetOpen())
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Terrain.Demo <cartella del dataset>"), FColor::Red);
			return;
		}

		const FGeoTileDataset& Dataset = Streaming->GetDataset();
		double West, South, East, North;
		Dataset.GetBoundingBox(West, South, East, North);

		// QUOTA. La prima versione partiva da 15 km "per vedere le valli". E'
		// una quota sbagliata per un primo avvio: con la nebbia atmosferica di
		// default di UE (ExponentialHeightFog piu' SkyAtmosphere) il terreno a
		// 20 km di distanza e' quasi interamente sostituito dal colore del
		// cielo, e si conclude che non viene disegnato. 6 km e' sopra le Alpi e
		// abbastanza vicino da vedere la geometria anche con la nebbia accesa.
		Georeference->TeleportViewTo(GeoWorld::Core::FGeodetic::FromDegrees(
			(South + North) * 0.5, (West + East) * 0.5, 6000.0));

		Quadtree->SetEnabled(true);
		Terrain->SetEnabled(true);
		Terrain->SetDebugOverlayEnabled(true);

		// WIREFRAME SPENTO. La prima versione lo accendeva "per vedere il
		// terreno grigio contro il cielo". Alla prima prova su un portatile era
		// diventato il problema: una passata di disegno in piu' su milioni di
		// triangoli, e uno schermo pieno di "una miriade di poligoni" che faceva
		// sembrare il LOD rotto. Il terreno grigio si distingue dal cielo con la
		// nebbia spenta (r.Fog 0) o con le ortofoto; il reticolo resta a un
		// comando di distanza.
		Terrain->SetWireframe(false);

		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Terreno attivo su '%s'. Quota 6 km sul centro del dataset."),
			*Dataset.GetDatasetName()));
		GeoTerrainConsole::Report(TEXT("Per vedere i triangoli: geo.Terrain.Wireframe 1 (costa: ridisegna ogni triangolo)."));
		GeoTerrainConsole::Report(TEXT("Scendi di quota: la geometria si raffina da sola."));
		GeoTerrainConsole::Report(TEXT("Per capire cosa fanno le gonne: geo.Terrain.Skirt 0"));
		GeoTerrainConsole::Report(TEXT("Se non vedi niente, in quest'ordine:"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  viewmode wireframe   (del motore: ignora materiali e facce)"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  geo.Terrain.Boxes 1  (scatole di debug sui bounds)"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  r.Fog 0              (la nebbia cancella il terreno lontano)"), FColor::Yellow);
		GeoTerrainConsole::Report(TEXT("  geo.Terrain.Diag     (i numeri del renderer)"), FColor::Yellow);
	}));

// ============================================================================
//  STRADE, FERROVIE, PISTE (Fase 8) -- docs/fase8-design.md
// ============================================================================

namespace GeoRoadsConsole
{
	static UGeoRoadsSubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoRoadsSubsystem>() : nullptr;
	}

	static UGeoVectorStreamingSubsystem* GetStreaming(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoVectorStreamingSubsystem>() : nullptr;
	}

	/** Apre il dataset e dice cosa c'e' dentro. Usato da Open e da Demo. */
	static bool Open(UWorld* World, const FString& Directory)
	{
		UGeoVectorStreamingSubsystem* Streaming = GetStreaming(World);
		UGeoRoadsSubsystem* Roads = Get(World);
		if (!Streaming || !Roads) { return false; }

		FString Error;
		if (!Streaming->OpenDataset(Directory, Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Strade: %s"), *Error), FColor::Red);
			return false;
		}
		// Le texture disegnate dal dataset di prima non valgono piu'.
		Roads->InvalidateAll();
		// Nemmeno i lampioni, che stanno lungo le stesse strade.
		if (UGeoStreetLightsSubsystem* Lights = World->GetSubsystem<UGeoStreetLightsSubsystem>()) { Lights->OnDatasetChanged(); }

		const FGeoVectorDataset& Dataset = Streaming->GetDataset();
		double West, South, East, North;
		Dataset.GetBoundingBox(West, South, East, North);
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Strade '%s': livelli %d..%d, %lld tile"),
			*Dataset.GetDatasetName(), Dataset.GetMinLevel(), Dataset.GetMaxLevel(),
			static_cast<long long>(Dataset.GetIndexedTileCount())));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Area: ovest %.4f  sud %.4f  est %.4f  nord %.4f"), West, South, East, North));
		if (!Dataset.GetClassWarning().IsEmpty())
		{
			GeoTerrainConsole::Report(Dataset.GetClassWarning(), FColor::Yellow);
		}
		return true;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoRoadsOpenCommand(
	TEXT("geo.Roads.Open"),
	TEXT("geo.Roads.Open <cartella> - apre un dataset di strade (geoworld build-roads)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Roads.Open <cartella del dataset>"), FColor::Red);
			return;
		}
		GeoRoadsConsole::Open(World, Args[0]);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoRoadsEnableCommand(
	TEXT("geo.Roads.Enable"),
	TEXT("geo.Roads.Enable <0|1> - disegna strade, ferrovie e piste sul terreno."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		if (!Roads) { return; }
		const bool bWas = Roads->IsEnabled();
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !bWas;
		Roads->SetEnabled(bValue);
		GeoTerrainConsole::Report(FString::Printf(TEXT("Strade: %s (era %s)"),
			bValue ? TEXT("ON") : TEXT("OFF"), bWas ? TEXT("ON") : TEXT("OFF")));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoRoadsStyleCommand(
	TEXT("geo.Roads.Style"),
	TEXT("geo.Roads.Style <realistico|mappa> - colori veri, o da carta stradale per controllare l'allineamento."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		if (!Roads) { return; }
		const FString Which = (Args.Num() >= 1) ? Args[0].ToLower() : FString();
		if (Which == TEXT("mappa") || Which == TEXT("map"))
		{
			Roads->SetStyle(GeoWorld::Roads::ERoadStyle::Map);
		}
		else if (Which == TEXT("realistico") || Which == TEXT("realistic"))
		{
			Roads->SetStyle(GeoWorld::Roads::ERoadStyle::Realistic);
		}
		else
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Roads.Style realistico | mappa"), FColor::Yellow);
		}
		GeoTerrainConsole::Report(FString::Printf(TEXT("Stile delle strade: %s"),
			Roads->GetStyle() == GeoWorld::Roads::ERoadStyle::Map ? TEXT("mappa") : TEXT("realistico")));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoRoadsResolutionCommand(
	TEXT("geo.Roads.Resolution"),
	TEXT("geo.Roads.Resolution <base> [livello piu' fine] - pixel per tile (potenze di 2, 64..2048)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		if (!Roads) { return; }
		if (Args.Num() >= 1)
		{
			const int32 Base = FCString::Atoi(*Args[0]);
			const int32 Finest = (Args.Num() >= 2) ? FCString::Atoi(*Args[1]) : Base * 2;
			Roads->SetResolution(Base, Finest);
		}
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Strade: %d pixel per tile, %d al livello piu' fine del terreno"),
			Roads->GetBaseResolution(), Roads->GetFinestResolution()));
		GeoTerrainConsole::Report(
			TEXT("  Ogni raddoppio quadruplica la memoria video: guarda geo.Roads.Debug 1"), FColor::White);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoRoadsBudgetCommand(
	TEXT("geo.Roads.Budget"),
	TEXT("geo.Roads.Budget <MB> - memoria video massima per le strade (le tile a schermo l'hanno sempre)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		if (!Roads) { return; }
		if (Args.Num() >= 1) { Roads->SetVideoBudgetMB(FCString::Atoi(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Budget video delle strade: %d MB"),
			Roads->GetVideoBudgetMB()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoRoadsStrengthCommand(
	TEXT("geo.Roads.Strength"),
	TEXT("geo.Roads.Strength <0..1> - quanto si vedono le strade sopra la foto (1 = come disegnate)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		if (!Roads) { return; }
		if (Args.Num() >= 1) { Roads->SetStrength(FCString::Atof(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Strade: forza %.2f"), Roads->GetStrength()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoRoads3DCommand(
	TEXT("geo.Roads.3D"),
	TEXT("geo.Roads.3D <0|1> - strade 3D (asfalto, segnaletica, binari, ponti) vicino alla camera."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		if (!Roads) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Roads->Is3DEnabled();
		Roads->Set3DEnabled(bValue);
		GeoTerrainConsole::Report(FString::Printf(TEXT("Strade 3D: %s"), bValue ? TEXT("ON") : TEXT("OFF")));
		if (bValue)
		{
			GeoTerrainConsole::Report(
				TEXT("  Compaiono sulle tile di terreno piu' fini: scendi sotto i 1.000-1.500 m dal suolo."),
				FColor::White);
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoRoads3DLevelsCommand(
	TEXT("geo.Roads.3DLevels"),
	TEXT("geo.Roads.3DLevels <1..3> - quanti livelli di terreno, dal piu' fine, hanno le strade 3D (piu' livelli = piu' lontano, piu' triangoli)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		if (!Roads) { return; }
		if (Args.Num() >= 1) { Roads->Set3DLevels(FCString::Atoi(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Strade 3D sui %d livelli di terreno piu' fini"),
			Roads->Get3DLevels()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoRoadsDebugCommand(
	TEXT("geo.Roads.Debug"),
	TEXT("geo.Roads.Debug <0|1> - overlay con le statistiche delle strade."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		if (!Roads) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Roads->IsDebugOverlayEnabled();
		Roads->SetDebugOverlayEnabled(bValue);
	}));

static FAutoConsoleCommandWithWorld GeoRoadsStatsCommand(
	TEXT("geo.Roads.Stats"),
	TEXT("Statistiche delle strade e del caricamento delle tile di linee."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		UGeoVectorStreamingSubsystem* Streaming = GeoRoadsConsole::GetStreaming(World);
		if (!Roads || !Streaming) { return; }

		const FGeoRoadsStats Stats = Roads->GetStats();
		const FGeoVectorStreamingStats StreamStats = Streaming->GetStats();
		GeoTerrainConsole::Report(TEXT("--- Strade ---"));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Tile: %d con le proprie strade, %d con quelle di un antenato, %d senza, %d in attesa, %d fuori budget"),
			Stats.TileConStrade, Stats.TileConStradeDiAntenato, Stats.TileSenzaStrade,
			Stats.TileInAttesa, Stats.TileFuoriBudget));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Texture: %d, %.0f/%.0f MB video; disegno medio %.1f ms"),
			Stats.TextureInMemoria, Stats.MemoriaVideoMB, Stats.BudgetVideoMB, Stats.MillisecondiPerDisegno));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("Tile di linee: %d in cache, %.1f/%.0f MB, %d letture (%.2f ms l'una), %d errori"),
			StreamStats.TileResidenti, StreamStats.MemoriaMB, StreamStats.BudgetMB,
			StreamStats.CaricamentiTotali, StreamStats.TempoMedioCaricamentoMs, StreamStats.ErroriDiCaricamento));
	}));

// --- geo.Roads.Demo -----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoRoadsDemoCommand(
	TEXT("geo.Roads.Demo"),
	TEXT("geo.Roads.Demo <terreno> <ortofoto|-> <strade> - apre tutto, accende e si mette sopra le strade."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		UGeoImagerySubsystem* Imagery = World ? World->GetSubsystem<UGeoImagerySubsystem>() : nullptr;
		UGeoImageryStreamingSubsystem* ImageStreaming = World ? World->GetSubsystem<UGeoImageryStreamingSubsystem>() : nullptr;
		UGeoTileStreamingSubsystem* Heights = World ? World->GetSubsystem<UGeoTileStreamingSubsystem>() : nullptr;
		UGeoQuadtreeSubsystem* Quadtree = World ? World->GetSubsystem<UGeoQuadtreeSubsystem>() : nullptr;
		UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World);
		UGeoVectorStreamingSubsystem* RoadStreaming = GeoRoadsConsole::GetStreaming(World);
		if (!Terrain || !Imagery || !ImageStreaming || !Heights || !Quadtree || !Georeference
		    || !Roads || !RoadStreaming)
		{
			return;
		}

		if (Args.Num() < 3)
		{
			GeoTerrainConsole::Report(
				TEXT("Uso: geo.Roads.Demo <terreno> <ortofoto, o - per nessuna> <strade>"), FColor::Red);
			return;
		}

		FString Error;
		if (!Heights->OpenDataset(Args[0], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Terreno: %s"), *Error), FColor::Red);
			return;
		}
		const bool bWithImagery = (Args[1] != TEXT("-"));
		if (bWithImagery && !ImageStreaming->OpenDataset(Args[1], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Ortofoto: %s"), *Error), FColor::Red);
			return;
		}
		if (!GeoRoadsConsole::Open(World, Args[2])) { return; }

		// Ci si mette sopra il centro delle STRADE, non del terreno: il terreno
		// puo' essere l'Italia intera e le strade solo Torino.
		double West, South, East, North;
		RoadStreaming->GetDataset().GetBoundingBox(West, South, East, North);
		Georeference->TeleportViewTo(GeoWorld::Core::FGeodetic::FromDegrees(
			(South + North) * 0.5, (West + East) * 0.5, 2500.0));

		Quadtree->SetEnabled(true);
		Terrain->SetEnabled(true);
		Terrain->SetWireframe(false);
		Imagery->SetEnabled(bWithImagery);
		Roads->SetEnabled(true);
		Roads->SetDebugOverlayEnabled(true);

		GeoTerrainConsole::Report(TEXT("Strade accese. Quota 2,5 km sopra il centro del dataset di strade."));
		GeoTerrainConsole::Report(TEXT("Le strade 3D compaiono scendendo sotto i 1.000-1.500 m dal suolo (geo.Roads.3D)."));
		GeoTerrainConsole::Report(TEXT("Per controllare l'allineamento: geo.Roads.Style mappa"));
		GeoTerrainConsole::Report(TEXT("Se non si vedono: geo.Imagery.CreateMaterial (serve il materiale con le strade)"));
	}));

// ============================================================================
//  geo.Hud -- la posizione sulla destra dello schermo
// ============================================================================
static FAutoConsoleCommandWithWorldAndArgs GeoHudCommand(
	TEXT("geo.Hud"),
	TEXT("geo.Hud <0|1> - latitudine, longitudine, quota e rotta sulla destra dello schermo (default 1)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoPositionHudSubsystem* Hud = World ? World->GetSubsystem<UGeoPositionHudSubsystem>() : nullptr;
		if (!Hud) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Hud->IsEnabled();
		Hud->SetEnabled(bValue);
		if (bValue) { GeoTerrainConsole::Report(TEXT("Posizione a schermo: ON")); }
		else { GeoTerrainConsole::Report(TEXT("Posizione a schermo: OFF")); }
	}));

// ============================================================================
//  geo.Water.* -- l'acqua (Fase 9) -- e geo.Weather.* -- il meteo
// ============================================================================

namespace GeoWaterConsole
{
	static UGeoWaterSubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoWaterSubsystem>() : nullptr;
	}

	static UGeoWaterStreamingSubsystem* GetStreaming(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoWaterStreamingSubsystem>() : nullptr;
	}

	/** Apre il dataset e dice cosa c'e' dentro. Usato da Open e da Demo. */
	static bool Open(UWorld* World, const FString& Directory)
	{
		UGeoWaterStreamingSubsystem* Streaming = GetStreaming(World);
		UGeoWaterSubsystem* Water = Get(World);
		if (!Streaming || !Water) { return false; }

		FString Error;
		if (!Streaming->OpenDataset(Directory, Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Acqua: %s"), *Error), FColor::Red);
			return false;
		}
		// Il terreno si rifa' scavato sotto l'acqua nuova.
		Water->OnDatasetChanged();

		const FGeoWaterDataset& Dataset = Streaming->GetDataset();
		double West, South, East, North;
		Dataset.GetBoundingBox(West, South, East, North);
		GeoTerrainConsole::Report(FString::Printf(TEXT("Acqua '%s': livelli %d..%d, %lld tile, regole %d"),
			*Dataset.GetDatasetName(), Dataset.GetMinLevel(), Dataset.GetMaxLevel(),
			static_cast<long long>(Dataset.GetIndexedTileCount()), Dataset.GetRulesVersion()));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Cartella: %s"), *Dataset.GetRootDirectory()));
		if (const FGeoOpenSeaPtr OpenSea = Dataset.GetOpenSea())
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Mare aperto: %lld tile senza terreno, tutte mare"),
				static_cast<long long>(OpenSea->Sea.Tiles.size())));
		}
		GeoTerrainConsole::Report(FString::Printf(TEXT("Area: ovest %.4f  sud %.4f  est %.4f  nord %.4f"), West, South, East, North));
		const FString Stale = Dataset.GetStaleReason();
		if (!Stale.IsEmpty()) { GeoTerrainConsole::Report(Stale, FColor::Red); }
		const FString Problem = Water->GetMaterialProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Red); }
		return true;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoWaterOpenCommand(
	TEXT("geo.Water.Open"),
	TEXT("geo.Water.Open <cartella> - apre un dataset d'acqua (geoworld build-water) e rifa' il terreno scavato."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Water.Open <cartella del dataset d'acqua>"), FColor::Red);
			return;
		}
		GeoWaterConsole::Open(World, Args[0]);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWaterEnableCommand(
	TEXT("geo.Water.Enable"),
	TEXT("geo.Water.Enable <0|1> - acqua e scavo del terreno (spegnendola il terreno torna quello del DEM)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWaterSubsystem* Water = GeoWaterConsole::Get(World);
		if (!Water) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Water->IsEnabled();
		Water->SetEnabled(bValue);
		if (bValue) { GeoTerrainConsole::Report(TEXT("Acqua: ON (il terreno si ricostruisce scavato)")); }
		else { GeoTerrainConsole::Report(TEXT("Acqua: OFF (il terreno torna quello del DEM)")); }
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWaterDebugCommand(
	TEXT("geo.Water.Debug"),
	TEXT("geo.Water.Debug <0|1> - overlay dell'acqua: superfici, attese, vento, mare."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWaterSubsystem* Water = GeoWaterConsole::Get(World);
		if (!Water) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Water->IsDebugOverlayEnabled();
		Water->SetDebugOverlayEnabled(bValue);
		if (!bValue && GEngine) { GEngine->ClearOnScreenDebugMessages(); }
	}));

static FAutoConsoleCommandWithWorld GeoWaterStatsCommand(
	TEXT("geo.Water.Stats"),
	TEXT("Statistiche dell'acqua."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoWaterSubsystem* Water = GeoWaterConsole::Get(World);
		if (!Water) { return; }
		const FGeoWaterStats Stats = Water->GetStats();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Superfici: %d tile, %d solo scavo, %d in attesa, %d triangoli"),
			Stats.TileConAcqua, Stats.TileVuote, Stats.TileInAttesa, Stats.Triangoli));
		const GeoWorld::Weather::FWind Wind = Water->GetWaveField().GetWind();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Mare: vento %.1f m/s da %.0f gradi, Hs %.2f m"),
			Wind.SpeedMs, Wind.FromDegrees, GeoWorld::Water::SignificantWaveHeight(Wind.SpeedMs)));
		const FString Problem = Water->GetMaterialProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Red); }
	}));

namespace GeoWeatherConsole
{
	static UGeoWeatherSubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoWeatherSubsystem>() : nullptr;
	}

	static FString Wind(double SpeedMs, double FromDegrees)
	{
		return FString(UTF8_TO_TCHAR(GeoWorld::Format::Wind(SpeedMs, FromDegrees).c_str()));
	}

	/** Il riassunto che ogni comando del meteo stampa dopo aver cambiato qualcosa. */
	static void Report(const UGeoWeatherSubsystem* Weather)
	{
		const GeoWorld::Weather::FWindSettings& Settings = Weather->GetSettings();
		const GeoWorld::Weather::FWind Reference = Weather->GetReferenceWind();
		const GeoWorld::Weather::FWind Sea = Weather->GetSeaWind();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Vento: %s a 10 m su un prato; turbolenza x%.2f, variabilita' %.2f"),
			*Wind(Reference.SpeedMs, Reference.FromDegrees), Settings.Turbulence, Settings.Variability));
		GeoTerrainConsole::Report(FString::Printf(TEXT("  sul mare %s -> mare completamente sviluppato: Hs %.2f m, onda di picco %.0f m"),
			*Wind(Sea.SpeedMs, Sea.FromDegrees), GeoWorld::Water::SignificantWaveHeight(Sea.SpeedMs),
			GeoWorld::Water::PeakWavelength(FMath::Max(Sea.SpeedMs, 0.5))), FColor::White);
		for (const GeoWorld::Weather::FWindLayer& Layer : Settings.Aloft)
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("  in quota, %.0f m s.l.m.: %s"), Layer.AltitudeM,
				*Wind(Layer.SpeedMs, Layer.FromDegrees)), FColor::White);
		}
	}

	static FString Text(const std::string& Value)
	{
		return FString(UTF8_TO_TCHAR(Value.c_str()));
	}

	/** Il riassunto dei comandi della precipitazione: cosa cade, la temperatura, il suolo. */
	static void ReportPrecipitation(const UGeoWeatherSubsystem* Weather)
	{
		const GeoWorld::Weather::FPrecipitationField& Precipitation = Weather->GetPrecipitationField();
		const GeoWorld::Weather::FPrecipitationSettings& Settings = Precipitation.GetSettings();
		static const TCHAR* KindNames[] = { TEXT("pioggia o neve secondo la quota"), TEXT("pioggia"), TEXT("neve"), TEXT("rovesci con grandine") };
		if (Settings.RateMmH > 0.0)
		{
			const FString Where = Settings.Coverage >= 0.999 ? FString(TEXT("dappertutto"))
				: FString::Printf(TEXT("su %.0f%% del suolo, rovesci da %.0f km"), 100.0 * Settings.Coverage, Settings.CellSizeKm);   /* percentuale, non-unita */
			GeoTerrainConsole::Report(FString::Printf(TEXT("Precipitazione: %s, %s mm/h nel cuore, %s"),
				KindNames[static_cast<int32>(Settings.Kind)], *Text(GeoWorld::Format::Number(Settings.RateMmH, 1)), *Where));
		}
		else
		{
			GeoTerrainConsole::Report(TEXT("Precipitazione: sereno"));
		}
		GeoTerrainConsole::Report(FString::Printf(TEXT("  %s al mare (cala di %s ogni km): zero termico %s, quota neve %s"),
			*Text(GeoWorld::Format::Number(Settings.SeaLevelTemperatureC, 1) + " " + GeoWorld::Format::Degree + "C"),
			*Text(GeoWorld::Format::Number(Settings.LapseRateCPerKm, 1) + " " + GeoWorld::Format::Degree + "C"),
			*Text(GeoWorld::Format::Metres(Precipitation.FreezingLevelM())),
			Settings.Kind == GeoWorld::Weather::EPrecipitationKind::Rain ? TEXT("nessuna (solo pioggia)")
				: Settings.Kind == GeoWorld::Weather::EPrecipitationKind::Snow ? TEXT("ovunque (solo neve)") : *Text(GeoWorld::Format::Metres(Precipitation.SnowLineM()))),
			FColor::White);
		const GeoWorld::Weather::FGroundWeather& GroundState = Weather->GetGround();
		GeoTerrainConsole::Report(FString::Printf(TEXT("  suolo bagnato %.0f%%, %s, %s"), 100.0 * GroundState.GetWetness(),   /* percentuale, non-unita */
			GroundState.HasSnow() ? *(TEXT("neve sopra ") + Text(GeoWorld::Format::Metres(GroundState.GetSnowCoverM()))) : TEXT("niente neve"),
			GroundState.HasIce() ? *(TEXT("ghiaccio sopra ") + Text(GeoWorld::Format::Metres(GroundState.GetIceLineM()))) : TEXT("niente ghiaccio")),
			FColor::White);
		if (Weather->GetHailMaxDepth() > 0.0)
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("  grandine posata: fino a %s mm (fonde con il caldo; geo.Weather.HailGround off la toglie)"),
				*Text(GeoWorld::Format::Number(Weather->GetHailMaxDepth(), 1))), FColor::White);
		}
		const FString Problem = Weather->GetRenderProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Yellow); }
		const double Activity = Weather->GetLightningSettings().Activity;
		if (Activity > 0.0)
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("  fulmini: attivita' %.1f (geo.Weather.Strike per vederne uno subito)%s"), Activity,
				Settings.Coverage >= 0.999 ? TEXT(" -- con la pioggia estesa sono rari: geo.Weather.Storm") : TEXT("")), FColor::White);
		}
	}

	/** Il riassunto delle nuvole: i cumuli, le nubi di pioggia, cosa manca. */
	static void ReportClouds(const UGeoWeatherSubsystem* Weather)
	{
		if (!Weather->AreCloudsEnabled())
		{
			GeoTerrainConsole::Report(TEXT("Nuvole: spente (la VolumetricCloud del livello, se c'e', torna com'era). geo.Weather.Clouds on per riaccenderle"));
			return;
		}
		const GeoWorld::Weather::FCloudSettings& Clouds = Weather->GetCloudSettings();
		if (Clouds.Cover > 0.0)
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Nuvole: cumuli su %.0f%% del cielo, base %s, alti fino a %s; densita' x%.2f"),
				100.0 * Clouds.Cover, *Text(GeoWorld::Format::Metres(Clouds.BaseM)), *Text(GeoWorld::Format::Metres(Clouds.FairThicknessM)),   /* percentuale, non-unita */
				Clouds.ExtinctionPerM / GeoWorld::Weather::FCloudSettings().ExtinctionPerM));
		}
		else
		{
			GeoTerrainConsole::Report(TEXT("Nuvole: niente cumuli"));
		}
		const GeoWorld::Weather::FPrecipitationField& Precipitation = Weather->GetPrecipitationField();
		const GeoWorld::Weather::FPrecipitationSettings& Rain = Precipitation.GetSettings();
		if (Rain.RateMmH > 0.0 && Rain.Coverage > 0.0)
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("  nubi di pioggia sopra la precipitazione: base %s, cime fino a %s"),
				*Text(GeoWorld::Format::Metres(GeoWorld::Weather::RainCloudBaseM(Clouds))),
				*Text(GeoWorld::Format::Metres(Precipitation.CloudTopM()))), FColor::White);
		}
		const FString Problem = Weather->GetCloudProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Yellow); }
		const FString Advice = Weather->GetCloudAdvice();
		if (!Advice.IsEmpty()) { GeoTerrainConsole::Report(Advice, FColor::Yellow); }
	}

	/** Rain, Snow, Hail, Precipitation: [mm/h] [copertura 0..1] [km dei rovesci]. */
	static void SetPrecipitation(UWorld* World, const TArray<FString>& Args, GeoWorld::Weather::EPrecipitationKind Kind,
	                             double DefaultRateMmH, double DefaultCoverage, double DefaultCellKm)
	{
		UGeoWeatherSubsystem* Weather = Get(World);
		if (!Weather) { return; }
		const double Rate = Args.Num() >= 1 ? FCString::Atod(*Args[0]) : DefaultRateMmH;
		const double Coverage = Args.Num() >= 2 ? FCString::Atod(*Args[1]) : DefaultCoverage;
		const double CellKm = Args.Num() >= 3 ? FCString::Atod(*Args[2]) : DefaultCellKm;
		Weather->SetPrecipitation(Kind, Rate, Coverage, CellKm);
		ReportPrecipitation(Weather);
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherWindCommand(
	TEXT("geo.Weather.Wind"),
	TEXT("geo.Weather.Wind <m/s> [gradi da cui soffia] [turbolenza 0..2] - il vento di riferimento: 10 m su un prato, come un METAR. Senza argomenti dice quello attuale."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1)
		{
			const GeoWorld::Weather::FWind Current = Weather->GetSettings().Reference;
			Weather->SetWind(FCString::Atod(*Args[0]), Args.Num() >= 2 ? FCString::Atod(*Args[1]) : Current.FromDegrees);
			if (Args.Num() >= 3) { Weather->SetTurbulence(FCString::Atod(*Args[2])); }
		}
		GeoWeatherConsole::Report(Weather);
		GeoTerrainConsole::Report(TEXT("  Il mare ci arriva in qualche secondo, senza scatti."), FColor::White);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherTurbulenceCommand(
	TEXT("geo.Weather.Turbulence"),
	TEXT("geo.Weather.Turbulence <0..2> - le raffiche: 0 aria liscia, 1 l'atmosfera vera, 2 il doppio."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1) { Weather->SetTurbulence(FCString::Atod(*Args[0])); }
		GeoWeatherConsole::Report(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherBreezesCommand(
	TEXT("geo.Weather.Breezes"),
	TEXT("geo.Weather.Breezes <0|1> - le brezze che fa il sole: di mare (di giorno) e di terra (di notte) sulla costa, di pendio e di valle in montagna. Seguono l'ora del cielo (geo.Sky.Time)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Weather->AreBreezesEnabled();
		Weather->SetBreezesEnabled(bValue);
		GeoTerrainConsole::Report(bValue ? TEXT("Brezze: ON") : TEXT("Brezze: OFF"));
		const FString Here = Weather->DescribeBreezes(0.2);
		if (bValue)
		{
			GeoTerrainConsole::Report(Here.IsEmpty() ? FString(TEXT("  qui adesso nessuna brezza (troppo vento, cielo coperto, o pianura lontana dall'acqua)"))
				: FString::Printf(TEXT("  qui a 10 m: %s"), *Here), FColor::White);
			if (!Weather->HasWaterMap())
			{
				GeoTerrainConsole::Report(TEXT("  la brezza di mare vuole il dataset dell'acqua (geo.Water.Open)"), FColor::Yellow);
			}
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherBreezeStrengthCommand(
	TEXT("geo.Weather.BreezeStrength"),
	TEXT("geo.Weather.BreezeStrength <0..3> - quanto sono forti le brezze (1 = come in natura: 3-6 m/s quella di mare, 1-3 quelle di pendio)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1) { Weather->SetBreezeStrength(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Brezze: forza x%.1f"), Weather->GetBreezeStrength()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherVariabilityCommand(
	TEXT("geo.Weather.Variability"),
	TEXT("geo.Weather.Variability <0..1> - il tempo che cambia da solo: velocita' e direzione derivano in decine di minuti."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1) { Weather->SetVariability(FCString::Atod(*Args[0])); }
		GeoWeatherConsole::Report(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherAloftCommand(
	TEXT("geo.Weather.WindAloft"),
	TEXT("geo.Weather.WindAloft <quota s.l.m. m> <m/s> <gradi> | clear - un vento in quota (sopra lo strato limite il vento lo segue)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() == 1 && Args[0].Equals(TEXT("clear"), ESearchCase::IgnoreCase))
		{
			Weather->ClearWindAloft();
		}
		else if (Args.Num() >= 3)
		{
			Weather->SetWindAloft(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), FCString::Atod(*Args[2]));
		}
		else
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Weather.WindAloft <quota s.l.m. m> <m/s> <gradi>  oppure  geo.Weather.WindAloft clear"),
				FColor::Red);
		}
		GeoWeatherConsole::Report(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherSeedCommand(
	TEXT("geo.Weather.Seed"),
	TEXT("geo.Weather.Seed <n> - il seme delle raffiche: stesso seme, stesse raffiche negli stessi punti."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather || Args.Num() < 1) { return; }
		Weather->SetSeed(static_cast<uint32>(FCString::Atoi(*Args[0])));
		GeoWeatherConsole::Report(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherDebugCommand(
	TEXT("geo.Weather.Debug"),
	TEXT("geo.Weather.Debug <0|1> - overlay del meteo: il vento (riferimento, mare, sotto di te, a 10 m, alla tua quota) e la precipitazione."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Weather->IsDebugOverlayEnabled();
		Weather->SetDebugOverlayEnabled(bValue);
		if (!bValue && GEngine) { GEngine->ClearOnScreenDebugMessages(); }
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherArrowsCommand(
	TEXT("geo.Weather.Arrows"),
	TEXT("geo.Weather.Arrows <quota sul suolo m> - frecce del vento attorno a te (lunghe quanto il vento fa in 20 s); 0 le spegne."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		const double Height = (Args.Num() >= 1) ? FCString::Atod(*Args[0]) : (Weather->GetArrowHeight() > 0.0 ? 0.0 : 50.0);
		Weather->SetArrowHeight(Height);
		GeoTerrainConsole::Report(Height > 0.0 ? FString::Printf(TEXT("Frecce del vento a %.0f m dal suolo"), Height)
		                                       : FString(TEXT("Frecce del vento spente")));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherRainCommand(
	TEXT("geo.Weather.Rain"),
	TEXT("geo.Weather.Rain [mm/h] [copertura 0..1] [km] - pioggia (default 4 mm/h, dappertutto). 1 debole, 4 moderata, 15 forte, 50 a dirotto."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoWeatherConsole::SetPrecipitation(World, Args, GeoWorld::Weather::EPrecipitationKind::Rain, 4.0, 1.0, 8.0);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherSnowCommand(
	TEXT("geo.Weather.Snow"),
	TEXT("geo.Weather.Snow [mm/h d'acqua] [copertura 0..1] [km] - neve a ogni quota (default 1 mm/h: ~1 cm di neve all'ora)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		GeoWeatherConsole::SetPrecipitation(World, Args, GeoWorld::Weather::EPrecipitationKind::Snow, 1.0, 1.0, 8.0);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherHailCommand(
	TEXT("geo.Weather.Hail"),
	TEXT("geo.Weather.Hail [mm/h] [copertura 0..1] [km] - temporali con grandine nei nuclei (default 30 mm/h, 40% del suolo, celle da 6 km)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		// La grandine viene dai temporali: e i temporali fulminano.
		if (UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World))
		{
			if (Weather->GetLightningSettings().Activity <= 0.0) { Weather->SetLightningActivity(1.0); }
		}
		GeoWeatherConsole::SetPrecipitation(World, Args, GeoWorld::Weather::EPrecipitationKind::Hail, 30.0, 0.4, 6.0);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherPrecipitationCommand(
	TEXT("geo.Weather.Precipitation"),
	TEXT("geo.Weather.Precipitation [mm/h] [copertura 0..1] [km] - pioggia o neve secondo la temperatura e la quota (default 3 mm/h). Senza argomenti con il sereno, dice com'e'."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() == 0 && Weather->GetPrecipitationSettings().RateMmH > 0.0)
		{
			GeoWeatherConsole::ReportPrecipitation(Weather);
			return;
		}
		GeoWeatherConsole::SetPrecipitation(World, Args, GeoWorld::Weather::EPrecipitationKind::Auto, 3.0, 1.0, 8.0);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherStormCommand(
	TEXT("geo.Weather.Storm"),
	TEXT("geo.Weather.Storm [mm/h] [copertura 0..1] [km] - temporali: rovesci (pioggia o neve secondo la quota) con i fulmini (default 25 mm/h, 35% del suolo, celle da 6 km)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Weather->GetLightningSettings().Activity <= 0.0) { Weather->SetLightningActivity(1.0); }
		GeoWeatherConsole::SetPrecipitation(World, Args, GeoWorld::Weather::EPrecipitationKind::Auto, 25.0, 0.35, 6.0);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherLightningCommand(
	TEXT("geo.Weather.Lightning"),
	TEXT("geo.Weather.Lightning <0..5> - quanti fulmini nei temporali: 0 nessuno, 1 un temporale normale (~5 al minuto per cella), 3 forte, 5 una supercella."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1) { Weather->SetLightningActivity(FCString::Atod(*Args[0])); }
		GeoWeatherConsole::ReportPrecipitation(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherStrikeCommand(
	TEXT("geo.Weather.Strike"),
	TEXT("geo.Weather.Strike [distanza m] [nube] - un fulmine adesso, davanti alla camera (default 1500 m; \"nube\": un lampo dentro la nube). Il tuono arriva dopo 3 s per km."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		const double Distance = Args.Num() >= 1 ? FMath::Max(50.0, FCString::Atod(*Args[0])) : 1500.0;
		const bool bInCloud = Args.Num() >= 2 && Args[1].Equals(TEXT("nube"), ESearchCase::IgnoreCase);
		if (!Weather->ForceStrike(Distance, !bInCloud))
		{
			GeoTerrainConsole::Report(TEXT("Nessuna camera: il fulmine va messo davanti a qualcuno."), FColor::Yellow);
			return;
		}
		GeoTerrainConsole::Report(FString::Printf(TEXT("Fulmine %s a %.0f m davanti a te: il tuono fra circa %.1f s."),
			bInCloud ? TEXT("nella nube") : TEXT("nube-suolo"), Distance, Distance / GeoWorld::Weather::SpeedOfSound(15.0)));
		if (!World || !World->IsGameWorld())
		{
			GeoTerrainConsole::Report(TEXT("  Fuori dal Play il tuono potrebbe non sentirsi: provalo in Play."), FColor::White);
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherThunderCommand(
	TEXT("geo.Weather.Thunder"),
	TEXT("geo.Weather.Thunder <0..2> - il volume del tuono (0 = muto, 1 = normale)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1) { Weather->SetThunderVolume(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Volume del tuono: %.2f"), Weather->GetThunderVolume()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherClearCommand(
	TEXT("geo.Weather.Clear"),
	TEXT("geo.Weather.Clear - torna il sereno, e niente fulmini. Il suolo si asciuga e la neve fonde da soli (in decine di minuti)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		Weather->ClearPrecipitation();
		Weather->SetLightningActivity(0.0);
		GeoWeatherConsole::ReportPrecipitation(Weather);
		GeoTerrainConsole::Report(TEXT("  Per asciugare subito: geo.Weather.Wetness 0 e geo.Weather.SnowCover off"), FColor::White);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherCloudsCommand(
	TEXT("geo.Weather.Clouds"),
	TEXT("geo.Weather.Clouds [copertura 0..1 | on | off] [base m s.l.m.] [spessore m] - i cumuli di bel tempo (default 0,25, base 1500 m, alti 1200 m). Le nubi di pioggia vengono dalla precipitazione. \"off\": niente nuvole."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1)
		{
			if (Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase)) { Weather->SetCloudsEnabled(false); }
			else if (Args[0].Equals(TEXT("on"), ESearchCase::IgnoreCase)) { Weather->SetCloudsEnabled(true); }
			else
			{
				const GeoWorld::Weather::FCloudSettings& Current = Weather->GetCloudSettings();
				Weather->SetCloudsEnabled(true);
				Weather->SetClouds(FCString::Atod(*Args[0]),
					Args.Num() >= 2 ? FCString::Atod(*Args[1]) : Current.BaseM,
					Args.Num() >= 3 ? FCString::Atod(*Args[2]) : Current.FairThicknessM);
			}
		}
		GeoWeatherConsole::ReportClouds(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherCloudDensityCommand(
	TEXT("geo.Weather.CloudDensity"),
	TEXT("geo.Weather.CloudDensity <x> - quanto sono fitte le nuvole: 1 normale (dentro si vede a ~130 m), 2 il doppio, 0,5 la meta'."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1) { Weather->SetCloudDensity(FCString::Atod(*Args[0])); }
		GeoWeatherConsole::ReportClouds(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherTemperatureCommand(
	TEXT("geo.Weather.Temperature"),
	TEXT("geo.Weather.Temperature <gradi C al livello del mare> [gradi C per km] - decide dove la pioggia diventa neve (default 15 e 6,5)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1)
		{
			const GeoWorld::Weather::FPrecipitationSettings& Current = Weather->GetPrecipitationSettings();
			Weather->SetTemperature(FCString::Atod(*Args[0]), Args.Num() >= 2 ? FCString::Atod(*Args[1]) : Current.LapseRateCPerKm);
		}
		GeoWeatherConsole::ReportPrecipitation(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherWetnessCommand(
	TEXT("geo.Weather.Wetness"),
	TEXT("geo.Weather.Wetness <0..1> - quanto e' bagnato il suolo, adesso (poi segue la pioggia da solo)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather || Args.Num() < 1) { return; }
		Weather->SetWetness(FCString::Atod(*Args[0]));
		GeoWeatherConsole::ReportPrecipitation(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherSnowCoverCommand(
	TEXT("geo.Weather.SnowCover"),
	TEXT("geo.Weather.SnowCover <quota s.l.m. m> | off - neve sul suolo sopra quella quota, adesso (poi scende con le nevicate e risale con il caldo)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather || Args.Num() < 1) { return; }
		if (Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase)) { Weather->ClearSnowCover(); }
		else { Weather->SetSnowCover(FCString::Atod(*Args[0])); }
		GeoWeatherConsole::ReportPrecipitation(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherIceCommand(
	TEXT("geo.Weather.Ice"),
	TEXT("geo.Weather.Ice <0..1> [quota s.l.m. m] | off - il suolo ghiacciato adesso, sopra quella quota (default: lo zero termico); poi gela o sgela da solo."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather || Args.Num() < 1) { return; }
		if (Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase)) { Weather->ClearIce(); }
		else
		{
			const GeoWorld::Weather::FPrecipitationField& Field = Weather->GetPrecipitationField();
			const double Freezing = Field.GetSettings().SeaLevelTemperatureC <= 0.0 ? -500.0 : Field.FreezingLevelM();
			Weather->SetIce(FCString::Atod(*Args[0]), Args.Num() >= 2 ? FCString::Atod(*Args[1]) : Freezing);
		}
		GeoWeatherConsole::ReportPrecipitation(Weather);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherHailGroundCommand(
	TEXT("geo.Weather.HailGround"),
	TEXT("geo.Weather.HailGround [mm] [raggio km] | off - grandine posata adesso attorno a te (default 8 mm in 3 km); poi fonde da sola."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		if (Args.Num() >= 1 && Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase))
		{
			Weather->ClearHailOnGround();
			GeoTerrainConsole::Report(TEXT("Grandine posata: tolta."));
			return;
		}
		const double DepthMm = Args.Num() >= 1 ? FCString::Atod(*Args[0]) : 8.0;
		const double RadiusKm = Args.Num() >= 2 ? FCString::Atod(*Args[1]) : 3.0;
		if (!Weather->AddHailOnGround(RadiusKm * 1000.0, DepthMm))
		{
			GeoTerrainConsole::Report(TEXT("Nessuna camera: la grandine va posata attorno a qualcuno."), FColor::Yellow);
			return;
		}
		GeoTerrainConsole::Report(FString::Printf(TEXT("Grandine posata: %.1f mm in %.1f km attorno a te. Fonde con il caldo (0,6 mm all'ora per grado)."),
			DepthMm, RadiusKm));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWeatherFogCommand(
	TEXT("geo.Weather.Fog"),
	TEXT("geo.Weather.Fog <0|1> - la precipitazione toglie visibilita' con la nebbia del livello (default 1)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoWeatherSubsystem* Weather = GeoWeatherConsole::Get(World);
		if (!Weather) { return; }
		const bool bValue = (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !Weather->IsFogEnabled();
		Weather->SetFogEnabled(bValue);
		GeoTerrainConsole::Report(bValue ? TEXT("Nebbia della precipitazione: ON") : TEXT("Nebbia della precipitazione: OFF (la nebbia del livello torna com'era)"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoWaterDemoCommand(
	TEXT("geo.Water.Demo"),
	TEXT("geo.Water.Demo <terreno> <ortofoto|-> <acqua> [strade|-] - apre tutto, accende e si mette sopra l'acqua."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		UGeoImagerySubsystem* Imagery = World ? World->GetSubsystem<UGeoImagerySubsystem>() : nullptr;
		UGeoImageryStreamingSubsystem* ImageStreaming = World ? World->GetSubsystem<UGeoImageryStreamingSubsystem>() : nullptr;
		UGeoTileStreamingSubsystem* Heights = World ? World->GetSubsystem<UGeoTileStreamingSubsystem>() : nullptr;
		UGeoQuadtreeSubsystem* Quadtree = World ? World->GetSubsystem<UGeoQuadtreeSubsystem>() : nullptr;
		UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		UGeoWaterSubsystem* Water = GeoWaterConsole::Get(World);
		UGeoWaterStreamingSubsystem* WaterStreaming = GeoWaterConsole::GetStreaming(World);
		if (!Terrain || !Imagery || !ImageStreaming || !Heights || !Quadtree || !Georeference || !Water || !WaterStreaming)
		{
			return;
		}
		if (Args.Num() < 3)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Water.Demo <terreno> <ortofoto, o -> <acqua> [strade, o -]"), FColor::Red);
			return;
		}

		FString Error;
		if (!Heights->OpenDataset(Args[0], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Terreno: %s"), *Error), FColor::Red);
			return;
		}
		const bool bWithImagery = (Args[1] != TEXT("-"));
		if (bWithImagery && !ImageStreaming->OpenDataset(Args[1], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Ortofoto: %s"), *Error), FColor::Red);
			return;
		}
		if (!GeoWaterConsole::Open(World, Args[2])) { return; }
		const bool bWithRoads = Args.Num() >= 4 && Args[3] != TEXT("-");
		if (bWithRoads && !GeoRoadsConsole::Open(World, Args[3])) { return; }

		// Sopra il centro dell'ACQUA, a 1,5 km: abbastanza bassi per vedere le
		// onde, abbastanza alti per vedere la riva.
		double West, South, East, North;
		WaterStreaming->GetDataset().GetBoundingBox(West, South, East, North);
		Georeference->TeleportViewTo(GeoWorld::Core::FGeodetic::FromDegrees((South + North) * 0.5, (West + East) * 0.5, 1500.0));

		Quadtree->SetEnabled(true);
		Terrain->SetEnabled(true);
		Terrain->SetWireframe(false);
		Imagery->SetEnabled(bWithImagery);
		if (UGeoRoadsSubsystem* Roads = GeoRoadsConsole::Get(World)) { Roads->SetEnabled(bWithRoads); }
		Water->SetEnabled(true);
		Water->SetDebugOverlayEnabled(true);

		GeoTerrainConsole::Report(TEXT("Acqua accesa. Quota 1,5 km sopra il centro del dataset d'acqua."));
		GeoTerrainConsole::Report(TEXT("Il vento: geo.Weather.Wind 12 270 (12 m/s da ovest). Le stampe della posizione: a destra."));
		GeoTerrainConsole::Report(TEXT("Se l'acqua non si vede: geo.Imagery.CreateMaterial (crea M_GeoWater e MPC_GeoWater)"));
	}));

// ============================================================================
//  geo.Vegetation.* -- gli alberi (geoworld build-vegetation)
// ============================================================================

namespace GeoVegetationConsole
{
	static UGeoVegetationSubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoVegetationSubsystem>() : nullptr;
	}

	static UGeoVegetationStreamingSubsystem* GetStreaming(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoVegetationStreamingSubsystem>() : nullptr;
	}

	/** Le percentuali del manifest, "bosco 28%, prato 3%". */
	static FString CoverText(const FGeoVegetationDataset& Dataset)
	{
		static const TPair<const TCHAR*, const TCHAR*> Names[] = {
			{ TEXT("Trees"), TEXT("bosco") }, { TEXT("Shrubs"), TEXT("arbusti") }, { TEXT("Grass"), TEXT("prato") },
			{ TEXT("Crops"), TEXT("campi") }, { TEXT("Built"), TEXT("costruito") }, { TEXT("Water"), TEXT("acqua") },
			{ TEXT("Bare"), TEXT("roccia") }, { TEXT("Snow"), TEXT("neve") } };
		FString Text;
		for (const TPair<const TCHAR*, const TCHAR*>& Name : Names)
		{
			const double* Fraction = Dataset.GetCover().Find(Name.Key);
			if (!Fraction || *Fraction < 0.005) { continue; }
			if (!Text.IsEmpty()) { Text += TEXT(", "); }
			Text += FString::Printf(TEXT("%s %.0f%%"), Name.Value, 100.0 * *Fraction);   /* percentuale, non-unita */
		}
		return Text;
	}

	/** Apre il dataset e dice cosa c'e' dentro. Usato da Open e da Demo. */
	static bool Open(UWorld* World, const FString& Directory)
	{
		UGeoVegetationStreamingSubsystem* Streaming = GetStreaming(World);
		UGeoVegetationSubsystem* Vegetation = Get(World);
		if (!Streaming || !Vegetation) { return false; }

		FString Error;
		if (!Streaming->OpenDataset(Directory, Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Vegetazione: %s"), *Error), FColor::Red);
			return false;
		}
		Vegetation->OnDatasetChanged();

		const FGeoVegetationDataset& Dataset = Streaming->GetDataset();
		double West, South, East, North;
		Dataset.GetBoundingBox(West, South, East, North);
		GeoTerrainConsole::Report(FString::Printf(TEXT("Vegetazione '%s': livello %d, %lld tile; %s"),
			*Dataset.GetDatasetName(), Dataset.GetLevel(), static_cast<long long>(Dataset.GetIndexedTileCount()), *CoverText(Dataset)));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Cartella: %s"), *Dataset.GetRootDirectory()));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Area: ovest %.4f  sud %.4f  est %.4f  nord %.4f"), West, South, East, North));
		const FString Problem = Vegetation->GetMaterialProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Red); }
		return true;
	}

	/** "1" / "0", o niente per invertire. */
	static bool Flag(const TArray<FString>& Args, bool bCurrent)
	{
		return (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !bCurrent;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoVegetationOpenCommand(
	TEXT("geo.Vegetation.Open"),
	TEXT("geo.Vegetation.Open <cartella> - apre un dataset di vegetazione (geoworld build-vegetation): gli alberi crescono attorno alla camera."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Vegetation.Open <cartella del dataset di vegetazione>"), FColor::Red);
			return;
		}
		GeoVegetationConsole::Open(World, Args[0]);
	}));

static FAutoConsoleCommandWithWorld GeoVegetationCloseCommand(
	TEXT("geo.Vegetation.Close"),
	TEXT("geo.Vegetation.Close - chiude il dataset di vegetazione: spariscono tutti gli alberi."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoVegetationStreamingSubsystem* Streaming = GeoVegetationConsole::GetStreaming(World);
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		if (!Streaming || !Vegetation) { return; }
		Streaming->CloseDataset();
		Vegetation->OnDatasetChanged();
		GeoTerrainConsole::Report(TEXT("Vegetazione chiusa."));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoVegetationEnableCommand(
	TEXT("geo.Vegetation.Enable"),
	TEXT("geo.Vegetation.Enable <0|1> - accende e spegne gli alberi (il dataset resta aperto)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		if (!Vegetation) { return; }
		const bool bValue = GeoVegetationConsole::Flag(Args, Vegetation->IsEnabled());
		Vegetation->SetEnabled(bValue);
		GeoTerrainConsole::Report(bValue ? TEXT("Vegetazione: ON") : TEXT("Vegetazione: OFF"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoVegetationDensityCommand(
	TEXT("geo.Vegetation.Density"),
	TEXT("geo.Vegetation.Density <0..4> - quanti alberi rispetto alla natura (1 = come la copertura del suolo; 0,5 = la meta'). Default 1."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		if (!Vegetation) { return; }
		if (Args.Num() >= 1) { Vegetation->SetDensity(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Densita' della vegetazione: %.2f (le celle si rifanno)"), Vegetation->GetDensity()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoVegetationRadiusCommand(
	TEXT("geo.Vegetation.Radius"),
	TEXT("geo.Vegetation.Radius <m> - fin dove ci sono alberi, in orizzontale anche in volo (default 3000; sopra quella quota niente). Le bande vicina e media si allargano insieme."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		if (!Vegetation) { return; }
		if (Args.Num() >= 1) { Vegetation->SetRadiusM(FCString::Atod(*Args[0])); }
		const GeoWorld::Vegetation::FBandSettings& Bands = Vegetation->GetBands();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Vegetazione: tutti gli alberi fino a %.0f m, la meta' fino a %.0f m, un quarto fino a %.0f m"),
			Bands.NearM, Bands.MidM, Bands.FarM));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoVegetationShadowsCommand(
	TEXT("geo.Vegetation.Shadows"),
	TEXT("geo.Vegetation.Shadows <0|1|2> - chi fa ombra: 0 nessuno, 1 gli alberi vicini (default), 2 tutti (con i modelli Nanite e le Virtual Shadow Maps)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		if (!Vegetation) { return; }
		if (Args.Num() >= 1) { Vegetation->SetShadowMode(FCString::Atoi(*Args[0])); }
		static const TCHAR* Names[3] = { TEXT("nessun albero"), TEXT("gli alberi vicini"), TEXT("tutti gli alberi") };
		GeoTerrainConsole::Report(FString::Printf(TEXT("Ombre della vegetazione: %s"), Names[FMath::Clamp(Vegetation->GetShadowMode(), 0, 2)]));
	}));

static FAutoConsoleCommandWithWorld GeoVegetationReloadModelsCommand(
	TEXT("geo.Vegetation.ReloadModels"),
	TEXT("geo.Vegetation.ReloadModels - rilegge la libreria dei modelli (Project Settings > Plugins > GeoWorld - Vegetazione) e rifa' gli alberi: dopo geo.Vegetation.CreateModels o dopo aver cambiato un modello."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		if (!Vegetation) { return; }
		Vegetation->ReloadModels();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Modelli degli alberi: %s"), *Vegetation->GetModelsDescription()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoVegetationFlipCommand(
	TEXT("geo.Vegetation.FlipWinding"),
	TEXT("geo.Vegetation.FlipWinding <0|1> - inverte le facce degli alberi: se li vedi \"dal di dentro\" (la chioma sparisce dal lato verso di te)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		if (!Vegetation) { return; }
		const bool bWas = Vegetation->IsFlipWinding();
		const bool bValue = GeoVegetationConsole::Flag(Args, bWas);
		Vegetation->SetFlipWinding(bValue);
		if (bValue == bWas)
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Facce degli alberi: era GIA' %s, nessun cambiamento"),
				bValue ? TEXT("invertito") : TEXT("normale")), FColor::Yellow);
			return;
		}
		GeoTerrainConsole::Report(bValue ? TEXT("Facce degli alberi: invertite") : TEXT("Facce degli alberi: normali"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoVegetationDebugCommand(
	TEXT("geo.Vegetation.Debug"),
	TEXT("geo.Vegetation.Debug <0|1> - overlay della vegetazione: celle per banda (contorni colorati), alberi per specie, attese."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		if (!Vegetation) { return; }
		const bool bValue = GeoVegetationConsole::Flag(Args, Vegetation->IsDebugOverlayEnabled());
		Vegetation->SetDebugOverlayEnabled(bValue);
		if (!bValue && GEngine) { GEngine->ClearOnScreenDebugMessages(); }
	}));

static FAutoConsoleCommandWithWorld GeoVegetationStatsCommand(
	TEXT("geo.Vegetation.Stats"),
	TEXT("Statistiche della vegetazione."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		UGeoVegetationStreamingSubsystem* Streaming = GeoVegetationConsole::GetStreaming(World);
		if (!Vegetation || !Streaming) { return; }
		if (!Streaming->IsDatasetOpen())
		{
			GeoTerrainConsole::Report(TEXT("Nessun dataset di vegetazione: geo.Vegetation.Open <cartella>"), FColor::Yellow);
			return;
		}
		const FGeoVegetationStats Stats = Vegetation->GetStats();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Alberi: %d (latifoglie %d, conifere %d, pini domestici %d, arbusti %d) in %d componenti"),
			Stats.GetTreeCount(), Stats.Latifoglie, Stats.Conifere, Stats.PiniDomestici, Stats.Arbusti, Stats.Componenti));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Celle: %d vicine, %d medie, %d lontane, %d vuote, %d in attesa, %d in coda; %.1f ms per cella"),
			Stats.CelleVicine, Stats.CelleMedie, Stats.CelleLontane, Stats.CelleVuote, Stats.CelleInAttesa, Stats.LavoriInCoda, Stats.MillisecondiPerCella));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Raggio %.0f m in orizzontale (fino a %.0f m di quota); camera a %.0f m/s: si carica prima davanti"),
			Vegetation->GetBands().FarM, Vegetation->GetBands().MaxAboveGroundM(), Stats.VelocitaMs));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Modelli: %s"), *Vegetation->GetModelsDescription()));
		const FGeoVegetationStreamingStats Loads = Streaming->GetStats();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Copertura del suolo: %d tile in memoria (%.1f MB), %d caricate, %d errori"),
			Loads.TileResidenti, Loads.MemoriaMB, Loads.CaricamentiTotali, Loads.ErroriDiCaricamento));
		const FString Problem = Vegetation->GetMaterialProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Red); }
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoVegetationDemoCommand(
	TEXT("geo.Vegetation.Demo"),
	TEXT("geo.Vegetation.Demo <terreno> <ortofoto|-> <vegetazione> [acqua|-] - apre tutto, accende e si mette 250 m sopra il centro della vegetazione."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		UGeoImagerySubsystem* Imagery = World ? World->GetSubsystem<UGeoImagerySubsystem>() : nullptr;
		UGeoImageryStreamingSubsystem* ImageStreaming = World ? World->GetSubsystem<UGeoImageryStreamingSubsystem>() : nullptr;
		UGeoTileStreamingSubsystem* Heights = World ? World->GetSubsystem<UGeoTileStreamingSubsystem>() : nullptr;
		UGeoQuadtreeSubsystem* Quadtree = World ? World->GetSubsystem<UGeoQuadtreeSubsystem>() : nullptr;
		UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World);
		UGeoVegetationStreamingSubsystem* VegetationStreaming = GeoVegetationConsole::GetStreaming(World);
		if (!Terrain || !Imagery || !ImageStreaming || !Heights || !Quadtree || !Georeference || !Vegetation || !VegetationStreaming)
		{
			return;
		}
		if (Args.Num() < 3)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Vegetation.Demo <terreno> <ortofoto, o -> <vegetazione> [acqua, o -]"), FColor::Red);
			return;
		}

		FString Error;
		if (!Heights->OpenDataset(Args[0], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Terreno: %s"), *Error), FColor::Red);
			return;
		}
		const bool bWithImagery = (Args[1] != TEXT("-"));
		if (bWithImagery && !ImageStreaming->OpenDataset(Args[1], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Ortofoto: %s"), *Error), FColor::Red);
			return;
		}
		if (!GeoVegetationConsole::Open(World, Args[2])) { return; }
		const bool bWithWater = Args.Num() >= 4 && Args[3] != TEXT("-");
		if (bWithWater && !GeoWaterConsole::Open(World, Args[3])) { return; }

		// 250 m sopra il punto piu' alto della tile di terreno al centro: si
		// vedono le chiome da vicino e il bosco che si dirada verso l'orizzonte.
		double West, South, East, North;
		VegetationStreaming->GetDataset().GetBoundingBox(West, South, East, North);
		const double CentreLat = (South + North) * 0.5, CentreLon = (West + East) * 0.5;
		const FGeoTileDataset& HeightDataset = Heights->GetDataset();
		float Lowest = 0.0f, Highest = 0.0f;
		uint32 X = 0, Y = 0;
		GeoWorld::Tiles::TileForLonLat(static_cast<uint32>(HeightDataset.GetMinLevel()), CentreLon, CentreLat, X, Y);
		const bool bKnown = HeightDataset.GetTileHeightRange(
			GeoWorld::Tiles::FTileKey{ static_cast<uint32>(HeightDataset.GetMinLevel()), X, Y }, Lowest, Highest);
		const double Altitude = (bKnown ? static_cast<double>(Highest) : 500.0) + 250.0;
		Georeference->TeleportViewTo(GeoWorld::Core::FGeodetic::FromDegrees(CentreLat, CentreLon, Altitude));

		Quadtree->SetEnabled(true);
		Terrain->SetEnabled(true);
		Terrain->SetWireframe(false);
		Imagery->SetEnabled(bWithImagery);
		if (UGeoWaterSubsystem* Water = GeoWaterConsole::Get(World)) { Water->SetEnabled(bWithWater); }
		Vegetation->SetEnabled(true);
		Vegetation->SetDebugOverlayEnabled(true);

		GeoTerrainConsole::Report(TEXT("Vegetazione accesa, 250 m sopra il centro del dataset. Scendi verso il bosco: le celle vicine hanno tutti gli alberi."));
		GeoTerrainConsole::Report(TEXT("Il vento li piega: geo.Weather.Wind 12 270. La neve li imbianca: geo.Weather.SnowCover 0"));
		GeoTerrainConsole::Report(TEXT("Se gli alberi sono grigi e fermi: geo.Imagery.CreateMaterial (crea M_GeoVegetation)"));
	}));

// ============================================================================
//  geo.Buildings.* -- gli edifici (geoworld build-buildings)
// ============================================================================

namespace GeoBuildingsConsole
{
	static UGeoBuildingsSubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoBuildingsSubsystem>() : nullptr;
	}

	static UGeoBuildingStreamingSubsystem* GetStreaming(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoBuildingStreamingSubsystem>() : nullptr;
	}

	/** I numeri del manifest, "case 1200, condomini 800, ...", i piu' numerosi per primi. */
	static FString ClassText(const FGeoBuildingDataset& Dataset)
	{
		static const TPair<const TCHAR*, const TCHAR*> Names[] = {
			{ TEXT("Other"), TEXT("generici") }, { TEXT("House"), TEXT("case") }, { TEXT("Apartments"), TEXT("condomini") },
			{ TEXT("Commercial"), TEXT("commerciali") }, { TEXT("Industrial"), TEXT("industriali") },
			{ TEXT("Religious"), TEXT("chiese") }, { TEXT("Civic"), TEXT("pubblici") }, { TEXT("Agricultural"), TEXT("agricoli") },
			{ TEXT("Small"), TEXT("box e baracche") }, { TEXT("Roof"), TEXT("pensiline") }, { TEXT("Tower"), TEXT("torri") },
			{ TEXT("Historic"), TEXT("storici") } };
		TArray<TPair<double, const TCHAR*>> Counts;
		for (const TPair<const TCHAR*, const TCHAR*>& Name : Names)
		{
			const double* Count = Dataset.GetByClass().Find(Name.Key);
			if (Count && *Count >= 1.0) { Counts.Emplace(*Count, Name.Value); }
		}
		Counts.Sort([](const TPair<double, const TCHAR*>& A, const TPair<double, const TCHAR*>& B) { return A.Key > B.Key; });
		FString Text;
		for (const TPair<double, const TCHAR*>& Count : Counts)
		{
			if (!Text.IsEmpty()) { Text += TEXT(", "); }
			Text += FString::Printf(TEXT("%s %.0f"), Count.Value, Count.Key);
		}
		return Text;
	}

	/** Apre il dataset e dice cosa c'e' dentro. Usato da Open e da Demo. */
	static bool Open(UWorld* World, const FString& Directory)
	{
		UGeoBuildingStreamingSubsystem* Streaming = GetStreaming(World);
		UGeoBuildingsSubsystem* Buildings = Get(World);
		if (!Streaming || !Buildings) { return false; }

		FString Error;
		if (!Streaming->OpenDataset(Directory, Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Edifici: %s"), *Error), FColor::Red);
			return false;
		}
		Buildings->OnDatasetChanged();

		const FGeoBuildingDataset& Dataset = Streaming->GetDataset();
		double West, South, East, North;
		Dataset.GetBoundingBox(West, South, East, North);
		GeoTerrainConsole::Report(FString::Printf(TEXT("Edifici '%s': livello %d, %lld tile, %lld edifici"),
			*Dataset.GetDatasetName(), Dataset.GetLevel(), static_cast<long long>(Dataset.GetIndexedTileCount()),
			static_cast<long long>(Dataset.GetBuildingCount())));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Per tipo: %s"), *ClassText(Dataset)));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Cartella: %s"), *Dataset.GetRootDirectory()));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Area: ovest %.4f  sud %.4f  est %.4f  nord %.4f"), West, South, East, North));
		const FString Problem = Buildings->GetMaterialProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Red); }
		return true;
	}

	/** "1" / "0", o niente per invertire. */
	static bool Flag(const TArray<FString>& Args, bool bCurrent)
	{
		return (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !bCurrent;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoBuildingsOpenCommand(
	TEXT("geo.Buildings.Open"),
	TEXT("geo.Buildings.Open <cartella> - apre un dataset di edifici (geoworld build-buildings): le citta' si alzano attorno alla camera."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() < 1)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Buildings.Open <cartella del dataset di edifici>"), FColor::Red);
			return;
		}
		GeoBuildingsConsole::Open(World, Args[0]);
	}));

static FAutoConsoleCommandWithWorld GeoBuildingsCloseCommand(
	TEXT("geo.Buildings.Close"),
	TEXT("geo.Buildings.Close - chiude il dataset di edifici: spariscono tutti gli edifici."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoBuildingStreamingSubsystem* Streaming = GeoBuildingsConsole::GetStreaming(World);
		UGeoBuildingsSubsystem* Buildings = GeoBuildingsConsole::Get(World);
		if (!Streaming || !Buildings) { return; }
		Streaming->CloseDataset();
		Buildings->OnDatasetChanged();
		GeoTerrainConsole::Report(TEXT("Edifici chiusi."));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoBuildingsEnableCommand(
	TEXT("geo.Buildings.Enable"),
	TEXT("geo.Buildings.Enable <0|1> - accende e spegne gli edifici (il dataset resta aperto)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoBuildingsSubsystem* Buildings = GeoBuildingsConsole::Get(World);
		if (!Buildings) { return; }
		const bool bValue = GeoBuildingsConsole::Flag(Args, Buildings->IsEnabled());
		Buildings->SetEnabled(bValue);
		GeoTerrainConsole::Report(bValue ? TEXT("Edifici: ON") : TEXT("Edifici: OFF"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoBuildingsRadiusCommand(
	TEXT("geo.Buildings.Radius"),
	TEXT("geo.Buildings.Radius <m> - fin dove ci sono edifici, in orizzontale anche in volo (default 8000; fino a 1,5 volte tanto di quota). Le bande vicina e media si allargano insieme."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoBuildingsSubsystem* Buildings = GeoBuildingsConsole::Get(World);
		if (!Buildings) { return; }
		if (Args.Num() >= 1) { Buildings->SetRadiusM(FCString::Atod(*Args[0])); }
		const GeoWorld::Cells::FBandSettings& Bands = Buildings->GetBands();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Edifici: tutti fino a %.0f m, senza i piu' piccoli fino a %.0f m, solo i grandi fino a %.0f m"),
			Bands.NearM, Bands.MidM, Bands.FarM));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoBuildingsShadowsCommand(
	TEXT("geo.Buildings.Shadows"),
	TEXT("geo.Buildings.Shadows <0|1|2> - chi fa ombra: 0 nessuno, 1 gli edifici vicini (default), 2 tutti."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoBuildingsSubsystem* Buildings = GeoBuildingsConsole::Get(World);
		if (!Buildings) { return; }
		if (Args.Num() >= 1) { Buildings->SetShadowMode(FCString::Atoi(*Args[0])); }
		static const TCHAR* Names[3] = { TEXT("nessun edificio"), TEXT("gli edifici vicini"), TEXT("tutti gli edifici") };
		GeoTerrainConsole::Report(FString::Printf(TEXT("Ombre degli edifici: %s"), Names[FMath::Clamp(Buildings->GetShadowMode(), 0, 2)]));
	}));

static FAutoConsoleCommandWithWorld GeoBuildingsReloadLandmarksCommand(
	TEXT("geo.Buildings.ReloadLandmarks"),
	TEXT("geo.Buildings.ReloadLandmarks - rilegge la libreria dei monumenti (Project Settings > Plugins > GeoWorld - Edifici) e rifa' le celle."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoBuildingsSubsystem* Buildings = GeoBuildingsConsole::Get(World);
		if (!Buildings) { return; }
		Buildings->ReloadLandmarks();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Monumenti nella libreria: %d (quelli scartati: Output Log, [GeoBuildings])"),
			Buildings->GetLandmarkCount()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoBuildingsDebugCommand(
	TEXT("geo.Buildings.Debug"),
	TEXT("geo.Buildings.Debug <0|1> - overlay degli edifici: celle per banda (contorni colorati), edifici, triangoli, monumenti."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoBuildingsSubsystem* Buildings = GeoBuildingsConsole::Get(World);
		if (!Buildings) { return; }
		const bool bValue = GeoBuildingsConsole::Flag(Args, Buildings->IsDebugOverlayEnabled());
		Buildings->SetDebugOverlayEnabled(bValue);
		if (!bValue && GEngine) { GEngine->ClearOnScreenDebugMessages(); }
	}));

static FAutoConsoleCommandWithWorld GeoBuildingsStatsCommand(
	TEXT("geo.Buildings.Stats"),
	TEXT("Statistiche degli edifici."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoBuildingsSubsystem* Buildings = GeoBuildingsConsole::Get(World);
		UGeoBuildingStreamingSubsystem* Streaming = GeoBuildingsConsole::GetStreaming(World);
		if (!Buildings || !Streaming) { return; }
		if (!Streaming->IsDatasetOpen())
		{
			GeoTerrainConsole::Report(TEXT("Nessun dataset di edifici: geo.Buildings.Open <cartella>"), FColor::Yellow);
			return;
		}
		const FGeoBuildingsStats Stats = Buildings->GetStats();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Edifici a schermo: %d, %d triangoli; monumenti: %d (%d nella libreria)"),
			Stats.Edifici, Stats.Triangoli, Stats.Monumenti, Buildings->GetLandmarkCount()));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Celle: %d vicine, %d medie, %d lontane, %d in attesa, %d in costruzione, %d in coda; %.1f ms per cella"),
			Stats.CelleVicine, Stats.CelleMedie, Stats.CelleLontane, Stats.CelleInAttesa, Stats.CostruzioniInCorso, Stats.LavoriInCoda, Stats.MillisecondiPerCella));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Raggio %.0f m in orizzontale (fino a %.0f m di quota); camera a %.0f m/s: si carica prima davanti"),
			Buildings->GetBands().FarM, Buildings->GetBands().MaxAboveGroundM(), Stats.VelocitaMs));
		const FGeoBuildingStreamingStats Loads = Streaming->GetStats();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Tile di edifici: %d in memoria (%.1f MB), %d caricate, %d errori"),
			Loads.TileResidenti, Loads.MemoriaMB, Loads.CaricamentiTotali, Loads.ErroriDiCaricamento));
		const FString Problem = Buildings->GetMaterialProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Red); }
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoBuildingsDemoCommand(
	TEXT("geo.Buildings.Demo"),
	TEXT("geo.Buildings.Demo <terreno> <ortofoto|-> <edifici> [vegetazione|-] - apre tutto, accende e si mette 300 m sopra la zona con piu' edifici."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		// I percorsi fra virgolette restano interi anche con gli spazi (GeoConsoleArgs.h).
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		UGeoTerrainSubsystem* Terrain = GeoTerrainConsole::Get(World);
		UGeoImagerySubsystem* Imagery = World ? World->GetSubsystem<UGeoImagerySubsystem>() : nullptr;
		UGeoImageryStreamingSubsystem* ImageStreaming = World ? World->GetSubsystem<UGeoImageryStreamingSubsystem>() : nullptr;
		UGeoTileStreamingSubsystem* Heights = World ? World->GetSubsystem<UGeoTileStreamingSubsystem>() : nullptr;
		UGeoQuadtreeSubsystem* Quadtree = World ? World->GetSubsystem<UGeoQuadtreeSubsystem>() : nullptr;
		UGeoreferenceSubsystem* Georeference = World ? World->GetSubsystem<UGeoreferenceSubsystem>() : nullptr;
		UGeoBuildingsSubsystem* Buildings = GeoBuildingsConsole::Get(World);
		UGeoBuildingStreamingSubsystem* BuildingStreaming = GeoBuildingsConsole::GetStreaming(World);
		if (!Terrain || !Imagery || !ImageStreaming || !Heights || !Quadtree || !Georeference || !Buildings || !BuildingStreaming)
		{
			return;
		}
		if (Args.Num() < 3)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Buildings.Demo <terreno> <ortofoto, o -> <edifici> [vegetazione, o -]"), FColor::Red);
			return;
		}

		FString Error;
		if (!Heights->OpenDataset(Args[0], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Terreno: %s"), *Error), FColor::Red);
			return;
		}
		const bool bWithImagery = (Args[1] != TEXT("-"));
		if (bWithImagery && !ImageStreaming->OpenDataset(Args[1], Error))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Ortofoto: %s"), *Error), FColor::Red);
			return;
		}
		if (!GeoBuildingsConsole::Open(World, Args[2])) { return; }
		const bool bWithVegetation = Args.Num() >= 4 && Args[3] != TEXT("-");
		if (bWithVegetation && !GeoVegetationConsole::Open(World, Args[3])) { return; }

		// 300 m sopra la tile con piu' edifici (il centro, di solito), o sopra
		// il centro del dataset: si vedono i tetti da vicino e la citta' che
		// si semplifica verso l'orizzonte.
		const FGeoBuildingDataset& Dataset = BuildingStreaming->GetDataset();
		double West, South, East, North;
		Dataset.GetBoundingBox(West, South, East, North);
		double CentreLat = (South + North) * 0.5, CentreLon = (West + East) * 0.5;
		GeoWorld::Tiles::FTileKey Busiest;
		if (Dataset.GetBusiestTile(Busiest))
		{
			const GeoWorld::Tiles::FTileBounds Bounds = GeoWorld::Tiles::GetTileBounds(Busiest.Level, Busiest.X, Busiest.Y);
			CentreLat = Bounds.CentreLat();
			CentreLon = Bounds.CentreLon();
		}
		const FGeoTileDataset& HeightDataset = Heights->GetDataset();
		float Lowest = 0.0f, Highest = 0.0f;
		uint32 X = 0, Y = 0;
		GeoWorld::Tiles::TileForLonLat(static_cast<uint32>(HeightDataset.GetMinLevel()), CentreLon, CentreLat, X, Y);
		const bool bKnown = HeightDataset.GetTileHeightRange(
			GeoWorld::Tiles::FTileKey{ static_cast<uint32>(HeightDataset.GetMinLevel()), X, Y }, Lowest, Highest);
		const double Altitude = (bKnown ? static_cast<double>(Highest) : 500.0) + 300.0;
		Georeference->TeleportViewTo(GeoWorld::Core::FGeodetic::FromDegrees(CentreLat, CentreLon, Altitude));

		Quadtree->SetEnabled(true);
		Terrain->SetEnabled(true);
		Terrain->SetWireframe(false);
		Imagery->SetEnabled(bWithImagery);
		if (UGeoVegetationSubsystem* Vegetation = GeoVegetationConsole::Get(World)) { Vegetation->SetEnabled(bWithVegetation); }
		Buildings->SetEnabled(true);
		Buildings->SetDebugOverlayEnabled(true);

		GeoTerrainConsole::Report(TEXT("Edifici accesi, 300 m sopra la zona con piu' edifici. Scendi: le celle vicine hanno tutto, con le finestre."));
		GeoTerrainConsole::Report(TEXT("La neve sui tetti: geo.Weather.SnowCover 0. I monumenti: Project Settings > Plugins > GeoWorld - Edifici"));
		GeoTerrainConsole::Report(TEXT("Se gli edifici sono grigi e senza finestre: geo.Imagery.CreateMaterial (crea M_GeoBuilding)"));
	}));

// ============================================================================
//  geo.Sky.* -- il giorno e la notte
// ============================================================================

namespace GeoSkyConsole
{
	static UGeoSkySubsystem* Get(UWorld* World)
	{
		return World ? World->GetSubsystem<UGeoSkySubsystem>() : nullptr;
	}

	/** Dove sono sole e luna adesso, in tre righe. */
	static void ReportState(const UGeoSkySubsystem* Sky)
	{
		const FGeoSkyState& State = Sky->GetState();
		if (!State.bValid)
		{
			GeoTerrainConsole::Report(TEXT("Cielo: in attesa della camera (apri un dataset o muovi la vista)"), FColor::Yellow);
			return;
		}
		const GeoWorld::Sky::FSkyBodies& Bodies = State.Bodies;
		GeoTerrainConsole::Report(FString::Printf(TEXT("Cielo: %s %s %s, velocita' x%g"),
			*State.LocalDate, *State.LocalClock, *State.ZoneName, Sky->GetSpeed()));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Sole: azimut %.0f, altezza %.1f gradi; sorge %s, tramonta %s"),
			Bodies.Sun.AzimuthDeg, Bodies.Sun.AltitudeDeg, *State.Sunrise, *State.Sunset));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Luna: %s %.0f%%, altezza %.1f gradi; sorge %s, tramonta %s"),
			Bodies.bMoonWaxing ? TEXT("crescente") : TEXT("calante"), 100.0 * Bodies.MoonIllumination,   /* percentuale, non-unita */
			Bodies.Moon.AltitudeDeg, *State.Moonrise, *State.Moonset));
		const FString Planets = Sky->DescribeVisiblePlanets();
		if (!Planets.IsEmpty()) { GeoTerrainConsole::Report(FString::Printf(TEXT("Pianeti in vista: %s"), *Planets)); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Stelle: %s, fino alla magnitudine %.1f"),
			Sky->GetCatalogStarCount() > 0 ? *FString::Printf(TEXT("%d vere"), Sky->GetCatalogStarCount()) : TEXT("finte (geo.Sky.Catalog)"),
			Sky->GetLimitingMagnitude()));
		if (!Sky->GetProblem().IsEmpty()) { GeoTerrainConsole::Report(Sky->GetProblem(), FColor::Red); }
		if (!Sky->GetAdvice().IsEmpty()) { GeoTerrainConsole::Report(Sky->GetAdvice(), FColor::Yellow); }
	}

	/** "1" / "0", o niente per invertire. */
	static bool Flag(const TArray<FString>& Args, bool bCurrent)
	{
		return (Args.Num() >= 1) ? (FCString::Atoi(*Args[0]) != 0) : !bCurrent;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoSkyTimeCommand(
	TEXT("geo.Sky.Time"),
	TEXT("geo.Sky.Time <HH:MM> [AAAA-MM-GG] - l'ora locale (e la data): geo.Sky.Time 18:30, geo.Sky.Time 21:00 2026-06-21. Senza argomenti dice dove sono sole e luna."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() >= 2)
		{
			int32 Year = 0, Month = 0, Day = 0;
			if (!GeoWorld::Sky::ParseDate(TCHAR_TO_UTF8(*Args[1]), Year, Month, Day))
			{
				GeoTerrainConsole::Report(TEXT("Data non valida: AAAA-MM-GG, per esempio 2026-06-21"), FColor::Red);
				return;
			}
			Sky->SetLocalDate(Year, Month, Day);
		}
		if (Args.Num() >= 1)
		{
			double Hours = 0.0;
			if (!GeoWorld::Sky::ParseClock(TCHAR_TO_UTF8(*Args[0]), Hours))
			{
				GeoTerrainConsole::Report(TEXT("Ora non valida: HH:MM, per esempio 18:30"), FColor::Red);
				return;
			}
			Sky->SetLocalHour(Hours);
			Sky->Tick(0.0f);
		}
		GeoSkyConsole::ReportState(Sky);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyDateCommand(
	TEXT("geo.Sky.Date"),
	TEXT("geo.Sky.Date <AAAA-MM-GG> - il giorno, alla stessa ora locale: geo.Sky.Date 2026-12-21 (il solstizio d'inverno)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		int32 Year = 0, Month = 0, Day = 0;
		if (Args.Num() < 1 || !GeoWorld::Sky::ParseDate(TCHAR_TO_UTF8(*Args[0]), Year, Month, Day))
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Sky.Date AAAA-MM-GG, per esempio 2026-06-21"), FColor::Red);
			return;
		}
		Sky->SetLocalDate(Year, Month, Day);
		Sky->Tick(0.0f);
		GeoSkyConsole::ReportState(Sky);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkySpeedCommand(
	TEXT("geo.Sky.Speed"),
	TEXT("geo.Sky.Speed <x> - quanto corre il tempo: 0 fermo, 1 come l'orologio, 60 un minuto al secondo, 600 un giorno in 2,4 minuti; negativo all'indietro."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() >= 1) { Sky->SetSpeed(FMath::Clamp(FCString::Atod(*Args[0]), -100000.0, 100000.0)); }
		if (Sky->GetSpeed() == 0.0)
		{
			GeoTerrainConsole::Report(TEXT("Il tempo e' fermo (geo.Sky.Speed 60: un minuto al secondo)"));
			return;
		}
		const double DaySeconds = 86400.0 / FMath::Abs(Sky->GetSpeed());
		const FString Day = DaySeconds >= 7200.0 ? FString::Printf(TEXT("%.1f ore"), DaySeconds / 3600.0)
			: (DaySeconds >= 120.0 ? FString::Printf(TEXT("%.1f minuti"), DaySeconds / 60.0) : FString::Printf(TEXT("%.0f secondi"), DaySeconds));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Il tempo corre x%g: un giorno in %s%s"), Sky->GetSpeed(), *Day,
			Sky->GetSpeed() < 0.0 ? TEXT(", all'indietro") : TEXT("")));
	}));

static FAutoConsoleCommandWithWorld GeoSkyNowCommand(
	TEXT("geo.Sky.Now"),
	TEXT("geo.Sky.Now - l'ora vera, adesso, e il tempo che corre come l'orologio."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		Sky->SetToNow();
		Sky->Tick(0.0f);
		GeoSkyConsole::ReportState(Sky);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyEnableCommand(
	TEXT("geo.Sky.Enable"),
	TEXT("geo.Sky.Enable <0|1> - il cielo muove il sole del livello (0: il sole, la nebbia e l'esposizione tornano come erano)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		const bool bValue = GeoSkyConsole::Flag(Args, Sky->IsEnabled());
		Sky->SetEnabled(bValue);
		GeoTerrainConsole::Report(bValue ? TEXT("Cielo: ON (il sole segue l'ora)") : TEXT("Cielo: OFF (il livello e' tornato com'era)"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyZoneCommand(
	TEXT("geo.Sky.Zone"),
	TEXT("geo.Sky.Zone <cet|ore> - il fuso: cet l'ora italiana (con l'ora legale d'estate), oppure lo scostamento fisso da UT (geo.Sky.Zone 0 = UT, 5.5 = India)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() >= 1)
		{
			GeoWorld::Sky::FTimeZone Zone;
			if (Args[0].Equals(TEXT("cet"), ESearchCase::IgnoreCase) || Args[0].Equals(TEXT("italia"), ESearchCase::IgnoreCase))
			{
				Zone.Kind = GeoWorld::Sky::ETimeZoneKind::CentralEurope;
			}
			else
			{
				Zone.Kind = GeoWorld::Sky::ETimeZoneKind::Fixed;
				Zone.FixedOffsetHours = FMath::Clamp(FCString::Atod(*Args[0]), -12.0, 14.0);
			}
			Sky->SetTimeZone(Zone);
			Sky->Tick(0.0f);
		}
		GeoSkyConsole::ReportState(Sky);
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyMoonCommand(
	TEXT("geo.Sky.MoonLight"),
	TEXT("geo.Sky.MoonLight <rapporto> - la luce della luna piena rispetto al sole (default 0.001; dal vero 0.0000025, troppo buio per un gioco)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() >= 1) { Sky->SetMoonRatio(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Luna piena: %g del sole"), Sky->GetMoonRatio()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyNightExposureCommand(
	TEXT("geo.Sky.NightExposure"),
	TEXT("geo.Sky.NightExposure <stop> - di notte l'esposizione scende di tanto (default -2; 0 = lascia fare all'esposizione automatica)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() >= 1) { Sky->SetNightExposureBias(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Esposizione di notte: %+.1f stop"), Sky->GetNightExposureBias()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkySunLuxCommand(
	TEXT("geo.Sky.SunLux"),
	TEXT("geo.Sky.SunLux <lux> - la luce del sole (0 = quella che aveva la luce del livello). Tutto il resto, luna compresa, si misura su questa."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() >= 1) { Sky->SetSunLux(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Sole: %.3g lux"), Sky->GetSunLux()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyStarsCommand(
	TEXT("geo.Sky.Stars"),
	TEXT("geo.Sky.Stars <0|1> - stelle, Via Lattea e luna con le fasi (M_GeoNightSky)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		const bool bValue = GeoSkyConsole::Flag(Args, Sky->IsNightSkyEnabled());
		Sky->SetNightSkyEnabled(bValue);
		GeoTerrainConsole::Report(bValue ? TEXT("Stelle e luna: ON") : TEXT("Stelle e luna: OFF"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyCityLightsCommand(
	TEXT("geo.Sky.CityLights"),
	TEXT("geo.Sky.CityLights <0|1> - le finestre degli edifici accese di notte."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		const bool bValue = GeoSkyConsole::Flag(Args, Sky->AreCityLightsEnabled());
		Sky->SetCityLightsEnabled(bValue);
		GeoTerrainConsole::Report(bValue ? TEXT("Finestre accese di notte: ON") : TEXT("Finestre accese di notte: OFF"));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyDebugCommand(
	TEXT("geo.Sky.Debug"),
	TEXT("geo.Sky.Debug <0|1> - overlay del cielo: ora, sole e luna (altezza, levate, tramonti, fase), luce, la scena."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		const bool bValue = GeoSkyConsole::Flag(Args, Sky->IsDebugOverlayEnabled());
		Sky->SetDebugOverlayEnabled(bValue);
		if (!bValue && GEngine) { GEngine->ClearOnScreenDebugMessages(); }
	}));

static FAutoConsoleCommandWithWorld GeoSkyStatsCommand(
	TEXT("geo.Sky.Stats"),
	TEXT("Dove sono il sole e la luna, e che ora e'."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		if (UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World)) { GeoSkyConsole::ReportState(Sky); }
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyDemoCommand(
	TEXT("geo.Sky.Demo"),
	TEXT("geo.Sky.Demo [velocita'] - un giorno intero di corsa: da prima dell'alba, 300 volte piu' veloce (un giorno in poco meno di 5 minuti), con l'overlay."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		Sky->SetEnabled(true);
		Sky->Tick(0.0f);
		const FGeoSkyState& State = Sky->GetState();
		// Quaranta minuti prima dell'alba di oggi (o le 5, se l'alba non c'e').
		double Hours = 5.0;
		if (GeoWorld::Sky::ParseClock(TCHAR_TO_UTF8(*State.Sunrise), Hours)) { Hours = FMath::Max(0.0, Hours - 40.0 / 60.0); }
		Sky->SetLocalHour(Hours);
		Sky->SetSpeed(Args.Num() >= 1 ? FCString::Atod(*Args[0]) : 300.0);
		Sky->SetDebugOverlayEnabled(true);
		Sky->Tick(0.0f);
		GeoTerrainConsole::Report(TEXT("Un giorno di corsa: l'alba, il sole che gira (e le ombre con lui), il tramonto, la notte con la luna e le finestre accese."));
		GeoTerrainConsole::Report(TEXT("Fermarsi: geo.Sky.Speed 0. Un'ora precisa: geo.Sky.Time 18:30. Le ombre delle montagne: geo.Terrain.Shadows 1"));
		GeoSkyConsole::ReportState(Sky);
	}));

// ============================================================================
//  Le stelle vere e i pianeti (Sky/Stars.h, GeoSkyStars.cpp)
// ============================================================================

static FAutoConsoleCommandWithWorldAndArgs GeoSkyCatalogCommand(
	TEXT("geo.Sky.Catalog"),
	TEXT("geo.Sky.Catalog <file .gst|off> - le stelle vere del catalogo di Yale (geoworld build-stars) al posto di quelle finte; off: si torna a quelle finte."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& RawArgs, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		if (Args.Num() >= 1 && Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase))
		{
			Sky->CloseStarCatalog();
		}
		else if (Args.Num() >= 1)
		{
			FString Error;
			if (!Sky->LoadStarCatalog(Args[0], Error))
			{
				GeoTerrainConsole::Report(FString::Printf(TEXT("Stelle: %s"), *Error), FColor::Red);
				return;
			}
		}
		if (Sky->GetCatalogStarCount() > 0)
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Stelle: %d vere, da %s (per tenerle: Project Settings -> GeoWorld - Cielo -> Star Catalog)"),
				Sky->GetCatalogStarCount(), *Sky->GetStarCatalogPath()));
		}
		else
		{
			GeoTerrainConsole::Report(TEXT("Stelle: quelle finte (geo.Sky.Catalog <file .gst>, il file di geoworld build-stars)"));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyPlanetsCommand(
	TEXT("geo.Sky.Planets"),
	TEXT("geo.Sky.Planets [0|1] - i pianeti a occhio nudo (Mercurio, Venere, Marte, Giove, Saturno); senza argomenti dice dove sono e quanto brillano."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() >= 1) { Sky->SetPlanetsEnabled(FCString::Atoi(*Args[0]) != 0); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Pianeti: %s; si vedono fino alla magnitudine %.1f"),
			Sky->ArePlanetsEnabled() ? TEXT("si'") : TEXT("no"), Sky->GetLimitingMagnitude()));
		for (int32 Index = 0; Index < GeoWorld::Sky::PlanetCount; ++Index)
		{
			const GeoWorld::Sky::EPlanet Planet = static_cast<GeoWorld::Sky::EPlanet>(Index);
			const GeoWorld::Sky::FPlanet& Seen = Sky->GetPlanet(Planet);
			const GeoWorld::Sky::FHorizontal Where = Sky->PlanetHorizontal(Planet);
			GeoTerrainConsole::Report(FString::Printf(TEXT("  %-9s magnitudine %+5.1f, azimut %5.1f, altezza %+5.1f gradi; %.0f gradi dal sole, a %.2f UA"),
				UTF8_TO_TCHAR(GeoWorld::Sky::PlanetName(Planet)), Seen.Magnitude, Where.AzimuthDeg, Where.AltitudeDeg, Seen.ElongationDeg, Seen.DistanceAu));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyStarBrightnessCommand(
	TEXT("geo.Sky.StarBrightness"),
	TEXT("geo.Sky.StarBrightness <x> - quanta luce fanno le stelle vere e i pianeti (1: una stella di magnitudine 0 come 1/50 del sole del livello)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() >= 1) { Sky->SetStarBrightness(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Stelle: luce x%.2f"), Sky->GetStarBrightness()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoSkyLookAtCommand(
	TEXT("geo.Sky.LookAt"),
	TEXT("geo.Sky.LookAt <astro> - gira la camera verso un astro: sole, luna, polare, mercurio, venere, marte, giove, saturno (nel Play)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoSkySubsystem* Sky = GeoSkyConsole::Get(World);
		if (!Sky) { return; }
		if (Args.Num() < 1)
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Sky.LookAt <sole|luna|polare|mercurio|venere|marte|giove|saturno>"), FColor::Red);
			return;
		}
		FVector Direction = FVector::ZeroVector;
		if (!Sky->WorldDirectionOf(Args[0], Direction))
		{
			GeoTerrainConsole::Report(FString::Printf(TEXT("Non conosco '%s' (o il cielo aspetta la camera)"), *Args[0]), FColor::Red);
			return;
		}
		APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
		if (!Player)
		{
			GeoTerrainConsole::Report(TEXT("Serve il Play: nell'editor la camera la muovi tu"), FColor::Yellow);
			return;
		}
		Player->SetControlRotation(Direction.Rotation());
		const double Altitude = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(Direction.Z, -1.0, 1.0)));
		GeoTerrainConsole::Report(FString::Printf(TEXT("Guardo %s: alto %.1f gradi%s"), *Args[0], Altitude,
			Altitude < 0.0 ? TEXT(" (sotto l'orizzonte: la Terra lo copre)") : TEXT("")));
	}));

// ============================================================================
//  I lampioni (Roads/GeoStreetLightsSubsystem.h)
// ============================================================================

namespace GeoLightsConsole
{
	static UGeoStreetLightsSubsystem* Get(UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = World ? World->GetSubsystem<UGeoStreetLightsSubsystem>() : nullptr;
		if (!Lights) { GeoTerrainConsole::Report(TEXT("Lampioni non disponibili in questo mondo."), FColor::Red); }
		return Lights;
	}

	static void ReportState(const UGeoStreetLightsSubsystem* Lights)
	{
		const FString Text = Lights->Describe();
		if (Text.IsEmpty())
		{
			GeoTerrainConsole::Report(TEXT("Lampioni: serve il dataset delle strade (geo.Roads.Open <cartella>): stanno lungo quelle."), FColor::Yellow);
			return;
		}
		const FGeoStreetLightsStats Stats = Lights->GetStats();
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: %s"), *Text));
		GeoTerrainConsole::Report(FString::Printf(
			TEXT("  luce %.1f lux; punti luce fino a %.0f m, pali fino a %.0f m; %d celle vicine, %d lontane, %d vuote, %d in attesa; %d pali"),
			Lights->GetAmbientLux(), Lights->GetRadiusM(), Lights->GetPoleRadiusM(), Stats.CelleVicine, Stats.CelleLontane,
			Stats.CelleVuote, Stats.CelleInAttesa, Stats.Pali));
		const FString Problem = Lights->GetMaterialProblem();
		if (!Problem.IsEmpty()) { GeoTerrainConsole::Report(Problem, FColor::Red); }
	}
}

static FAutoConsoleCommandWithWorldAndArgs GeoLightsEnableCommand(
	TEXT("geo.Lights.Enable"),
	TEXT("geo.Lights.Enable <0|1> - accende e spegne i lampioni lungo le strade (il dataset delle strade resta aperto)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		if (Args.Num() >= 1) { Lights->SetEnabled(FCString::Atoi(*Args[0]) != 0); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: %s"), Lights->IsEnabled() ? TEXT("si'") : TEXT("no")));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsRadiusCommand(
	TEXT("geo.Lights.Radius"),
	TEXT("geo.Lights.Radius <m> [pali m] - fin dove si vedono i punti luce (default 8000) e i pali (default 700)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		if (Args.Num() >= 1) { Lights->SetRadiusM(FCString::Atod(*Args[0])); }
		if (Args.Num() >= 2) { Lights->SetPoleRadiusM(FCString::Atod(*Args[1])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: punti luce fino a %.0f m, pali fino a %.0f m"),
			Lights->GetRadiusM(), Lights->GetPoleRadiusM()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsCountCommand(
	TEXT("geo.Lights.Count"),
	TEXT("geo.Lights.Count <n> - quante luci vere (spot) sui lampioni accesi piu' vicini: fanno le pozze di luce (default 48, 0 nessuna)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		if (Args.Num() >= 1) { Lights->SetLightCount(FCString::Atoi(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: %d luci vere"), Lights->GetLightCount()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsBrightnessCommand(
	TEXT("geo.Lights.Brightness"),
	TEXT("geo.Lights.Brightness <x> - quanta luce fanno (1: al piede del palo 1/50 del sole del livello, venti lune piene)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		if (Args.Num() >= 1) { Lights->SetBrightness(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: luce x%.2f"), Lights->GetBrightness()));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsDimmingCommand(
	TEXT("geo.Lights.Dimming"),
	TEXT("geo.Lights.Dimming <0..1> - la riduzione del flusso nel cuore della notte, dalle 00:30 alle 04:30 (default 0,3: -30%)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		if (Args.Num() >= 1) { Lights->SetDimming(FCString::Atod(*Args[0])); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: di notte il flusso scende del %.0f%%"), Lights->GetDimming() * 100.0));   /* percentuale, non-unita */
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsShadowsCommand(
	TEXT("geo.Lights.Shadows"),
	TEXT("geo.Lights.Shadows <0|1> - le luci vere fanno ombra (costa: una mappa d'ombra per luce; default no)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		if (Args.Num() >= 1) { Lights->SetShadows(FCString::Atoi(*Args[0]) != 0); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: ombre %s"), Lights->AreShadowsEnabled() ? TEXT("si'") : TEXT("no")));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsForceCommand(
	TEXT("geo.Lights.Force"),
	TEXT("geo.Lights.Force <auto|on|off> - auto: la fotocellula (dopo il tramonto); on: sempre accesi (per guardarli di giorno); off: sempre spenti."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		if (Args.Num() >= 1)
		{
			const FString Mode = Args[0].ToLower();
			Lights->SetForce((Mode == TEXT("on") || Mode == TEXT("1")) ? 1 : ((Mode == TEXT("off") || Mode == TEXT("0")) ? 0 : -1));
		}
		static const TCHAR* Names[3] = { TEXT("auto (la fotocellula)"), TEXT("sempre spenti"), TEXT("sempre accesi") };
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: %s"), Names[FMath::Clamp(Lights->GetForce() + 1, 0, 2)]));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsDensityCommand(
	TEXT("geo.Lights.Density"),
	TEXT("geo.Lights.Density <km/km2> [residenziali] - quanto deve essere fitta la rete di strade di casa perche' una strada abbia i lampioni (default 3 le principali, 1 le residenziali)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		GeoWorld::StreetLights::FStreetLightSettings Settings = Lights->GetPlacement();
		if (Args.Num() >= 1) { Settings.UrbanDensity = FMath::Clamp(FCString::Atod(*Args[0]), 0.0, 100.0); }
		if (Args.Num() >= 2) { Settings.HamletDensity = FMath::Clamp(FCString::Atod(*Args[1]), 0.0, 100.0); }
		if (Args.Num() >= 1) { Lights->SetPlacement(Settings); }
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni: sulle principali da %.1f km/km2 di strade di casa, sulle residenziali da %.1f"),
			Lights->GetPlacement().UrbanDensity, Lights->GetPlacement().HamletDensity));
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsDebugCommand(
	TEXT("geo.Lights.Debug"),
	TEXT("geo.Lights.Debug <0|1> - overlay dei lampioni: la luce, le celle (verdi con i pali, arancio solo punti luce), le luci vere (sfere gialle)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		Lights->SetDebugOverlayEnabled(Args.Num() >= 1 ? FCString::Atoi(*Args[0]) != 0 : !Lights->IsDebugOverlayEnabled());
	}));

static FAutoConsoleCommandWithWorld GeoLightsStatsCommand(
	TEXT("geo.Lights.Stats"),
	TEXT("I lampioni: accesi o spenti, quanti, la luce che c'e'."),
	FConsoleCommandWithWorldDelegate::CreateStatic([](UWorld* World)
	{
		if (UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World)) { GeoLightsConsole::ReportState(Lights); }
	}));

static FAutoConsoleCommandWithWorldAndArgs GeoLightsDemoCommand(
	TEXT("geo.Lights.Demo"),
	TEXT("geo.Lights.Demo [HH:MM] - porta il cielo alla sera (default 22:00), ferma l'orologio, accende i lampioni e l'overlay. Serve il dataset delle strade."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
		[](const TArray<FString>& Args, UWorld* World)
	{
		UGeoStreetLightsSubsystem* Lights = GeoLightsConsole::Get(World);
		if (!Lights) { return; }
		double Hours = 22.0;
		if (Args.Num() >= 1 && !GeoWorld::Sky::ParseClock(TCHAR_TO_UTF8(*Args[0]), Hours))
		{
			GeoTerrainConsole::Report(TEXT("Uso: geo.Lights.Demo [HH:MM]"), FColor::Red);
			return;
		}
		if (UGeoSkySubsystem* Sky = World->GetSubsystem<UGeoSkySubsystem>())
		{
			Sky->SetEnabled(true);
			Sky->SetSpeed(0.0);
			Sky->SetLocalHour(Hours);
		}
		Lights->SetEnabled(true);
		Lights->SetForce(-1);
		Lights->SetDebugOverlayEnabled(true);
		GeoTerrainConsole::Report(FString::Printf(TEXT("Lampioni alle %02d:%02d: le file di punti luce da lontano, i pali e le pozze di luce da vicino."),
			static_cast<int32>(Hours), static_cast<int32>(FMath::Fmod(Hours, 1.0) * 60.0 + 0.5) % 60));
		GeoTerrainConsole::Report(TEXT("Quando si accendono: geo.Sky.Time 20:30 e geo.Sky.Speed 60. Di giorno, per guardarli: geo.Lights.Force on"));
		GeoLightsConsole::ReportState(Lights);
	}));
