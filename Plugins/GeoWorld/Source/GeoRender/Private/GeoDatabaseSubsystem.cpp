#include "GeoDatabaseSubsystem.h"

#include "GeoConsoleArgs.h"
#include "GeoCoreModule.h"
#include "Georeference/GeoWorldSettings.h"

#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	/** Gli strati che si sanno aprire, e con che comando (quelli di sempre). */
	struct FGeoDatabaseOpener
	{
		const TCHAR* Layer;
		const TCHAR* Command;
	};

	const FGeoDatabaseOpener GeoDatabaseOpeners[] = {
		// Il terreno per primo: apre il dataset, accende LOD e terreno, porta la camera a 6 km sul centro.
		{ TEXT("terreno"), TEXT("geo.Terrain.Demo") },
		{ TEXT("ortofoto"), TEXT("geo.Imagery.Open") },
		{ TEXT("strade"), TEXT("geo.Roads.Open") },
		{ TEXT("acqua"), TEXT("geo.Water.Open") },
		{ TEXT("vegetazione"), TEXT("geo.Vegetation.Open") },
		{ TEXT("edifici"), TEXT("geo.Buildings.Open") },
	};
}

bool UGeoDatabaseSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) { return false; }
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE);
}

void UGeoDatabaseSubsystem::OnWorldBeginPlay(UWorld& PlayWorld)
{
	Super::OnWorldBeginPlay(PlayWorld);
	const FString Folder = GetDefault<UGeoWorldSettings>()->DatabaseOnStart.TrimStartAndEnd();
	if (Folder.IsEmpty()) { return; }
	TArray<FString> Lines;
	FString Error;
	if (!OpenDatabase(Folder, Lines, Error))
	{
		UE_LOG(LogGeoWorld, Warning, TEXT("[GeoWorld] Database On Start: %s"), *Error);
		return;
	}
	for (const FString& Line : Lines) { UE_LOG(LogGeoWorld, Log, TEXT("[GeoWorld] %s"), *Line); }
}

FString UGeoDatabaseSubsystem::OpenCommandFor(const FString& LayerName)
{
	for (const FGeoDatabaseOpener& Opener : GeoDatabaseOpeners)
	{
		if (LayerName.Equals(Opener.Layer, ESearchCase::IgnoreCase)) { return Opener.Command; }
	}
	return FString();
}

FString UGeoDatabaseSubsystem::ResolveFolder(const FString& Folder)
{
	const FString Clean = Folder.TrimStartAndEnd().TrimQuotes();
	if (FPaths::IsRelative(Clean))
	{
		// Senza la base, ConvertRelativePathToFull partirebbe dalla cartella dell'eseguibile
		// (Engine\Binaries\Win64): per "Database/esempio" non e' quella che si intende.
		const FString InProject = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Clean);
		if (FPaths::DirectoryExists(InProject)) { return InProject; }
	}
	return FPaths::ConvertRelativePathToFull(Clean);
}

bool UGeoDatabaseSubsystem::ReadDatabase(const FString& Folder, FGeoDatabaseInfo& Out, FString& OutError)
{
	const FString Root = ResolveFolder(Folder);
	const FString Path = FPaths::Combine(Root, TEXT("database.json"));
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutError = FString::Printf(TEXT("non trovo %s: e' la cartella di un database (geoworld database)?"), *Path);
		return false;
	}
	TSharedPtr<FJsonObject> Document;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
	if (!FJsonSerializer::Deserialize(Reader, Document) || !Document.IsValid())
	{
		OutError = FString::Printf(TEXT("%s non e' un JSON valido"), *Path);
		return false;
	}
	FString Kind;
	if (!Document->TryGetStringField(TEXT("datasetKind"), Kind) || Kind != TEXT("database"))
	{
		OutError = FString::Printf(TEXT("%s non descrive un database"), *Path);
		return false;
	}

	Out = FGeoDatabaseInfo();
	Document->TryGetStringField(TEXT("name"), Out.Name);
	Document->TryGetStringField(TEXT("description"), Out.Description);
	Document->TryGetStringField(TEXT("created"), Out.Created);
	const TSharedPtr<FJsonObject>* Box = nullptr;
	if (Document->TryGetObjectField(TEXT("boundingBox"), Box) && Box && Box->IsValid())
	{
		(*Box)->TryGetNumberField(TEXT("west"), Out.West);
		(*Box)->TryGetNumberField(TEXT("south"), Out.South);
		(*Box)->TryGetNumberField(TEXT("east"), Out.East);
		(*Box)->TryGetNumberField(TEXT("north"), Out.North);
	}
	const TSharedPtr<FJsonObject>* Layers = nullptr;
	const TArray<TSharedPtr<FJsonValue>>* Order = nullptr;
	if (!Document->TryGetObjectField(TEXT("layers"), Layers) || !Layers || !Layers->IsValid()
		|| !Document->TryGetArrayField(TEXT("openOrder"), Order) || !Order)
	{
		OutError = FString::Printf(TEXT("%s non elenca gli strati (layers, openOrder)"), *Path);
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Order)
	{
		FString Name;
		if (!Value.IsValid() || !Value->TryGetString(Name)) { continue; }
		const TSharedPtr<FJsonObject>* Layer = nullptr;
		if (!(*Layers)->TryGetObjectField(Name, Layer) || !Layer || !Layer->IsValid()) { continue; }
		FGeoDatabaseLayer Entry;
		Entry.Name = Name;
		FString Relative = Name;
		(*Layer)->TryGetStringField(TEXT("path"), Relative);
		Entry.Folder = FPaths::Combine(Root, Relative);
		(*Layer)->TryGetStringField(TEXT("kind"), Entry.Kind);
		(*Layer)->TryGetNumberField(TEXT("sizeMb"), Entry.SizeMb);
		Out.Layers.Add(Entry);
	}
	if (Out.Layers.Num() == 0 || !Out.Layers[0].Name.Equals(TEXT("terreno"), ESearchCase::IgnoreCase))
	{
		OutError = TEXT("il database non comincia dal terreno: gli altri strati si appoggiano su di lui");
		return false;
	}
	return true;
}

bool UGeoDatabaseSubsystem::OpenDatabase(const FString& Folder, TArray<FString>& OutLines, FString& OutError)
{
	FGeoDatabaseInfo Info;
	if (!ReadDatabase(Folder, Info, OutError)) { return false; }
	UWorld* World = GetWorld();
	OutLines.Add(FString::Printf(TEXT("Database '%s': %s"), *Info.Name, *Info.Description));
	for (const FGeoDatabaseLayer& Layer : Info.Layers)
	{
		const FString Command = OpenCommandFor(Layer.Name);
		if (Command.IsEmpty())
		{
			OutLines.Add(FString::Printf(TEXT("  %s: pronto (%.0f MB), Unreal non lo usa ancora%s"), *Layer.Name, Layer.SizeMb,
				Layer.Name == TEXT("materiali") ? TEXT(": servira' ai sensori (infrarosso, visori notturni, radar)") : TEXT("")));
			continue;
		}
		// Il comando di sempre, con il percorso fra virgolette (GeoConsoleArgs.h: anche con gli spazi).
		const FString Line = FString::Printf(TEXT("%s \"%s\""), *Command, *Layer.Folder);
		IConsoleManager::Get().ProcessUserConsoleInput(*Line, *GLog, World);
		OutLines.Add(FString::Printf(TEXT("  %s (%.0f MB): %s"), *Layer.Name, Layer.SizeMb, *Command));
	}
	OpenFolder = ResolveFolder(Folder);
	return true;
}

// ============================================================================
//  Comandi
// ============================================================================

namespace GeoDatabaseConsole
{
	static void Report(const FString& Message, const FColor& Colour = FColor::Cyan)
	{
		UE_LOG(LogGeoWorld, Log, TEXT("%s"), *Message);
		if (GEngine) { GEngine->AddOnScreenDebugMessage(-1, 12.0f, Colour, Message); }
	}
}

// --- geo.Database.Open ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoDatabaseOpenCommand(
	TEXT("geo.Database.Open"),
	TEXT("geo.Database.Open <cartella> - apre un database intero (geoworld database): terreno, ortofoto, strade, acqua, vegetazione, edifici. Un percorso relativo (Database/esempio) parte dalla cartella del progetto."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		UGeoDatabaseSubsystem* Database = World ? World->GetSubsystem<UGeoDatabaseSubsystem>() : nullptr;
		if (!Database)
		{
			GeoDatabaseConsole::Report(TEXT("Il database si apre nel Play (o nel gioco)."), FColor::Yellow);
			return;
		}
		if (Args.Num() < 1)
		{
			GeoDatabaseConsole::Report(TEXT("Uso: geo.Database.Open \"<cartella del database>\" (quella con database.json)"), FColor::Yellow);
			return;
		}
		TArray<FString> Lines;
		FString Error;
		if (!Database->OpenDatabase(Args[0], Lines, Error))
		{
			GeoDatabaseConsole::Report(FString::Printf(TEXT("Errore: %s"), *Error), FColor::Red);
			return;
		}
		for (const FString& Line : Lines) { GeoDatabaseConsole::Report(Line, FColor::White); }
	}));

// --- geo.Database.Info ----------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GeoDatabaseInfoCommand(
	TEXT("geo.Database.Info"),
	TEXT("geo.Database.Info [cartella] - cosa c'e' in un database (di serie quello aperto): l'area, gli strati, quanto pesano."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& RawArgs, UWorld* World)
	{
		const TArray<FString> Args = GeoWorld::Console::QuotedArgs(RawArgs);
		const UGeoDatabaseSubsystem* Database = World ? World->GetSubsystem<UGeoDatabaseSubsystem>() : nullptr;
		const FString Folder = Args.Num() >= 1 ? Args[0] : (Database ? Database->GetOpenFolder() : FString());
		if (Folder.IsEmpty())
		{
			GeoDatabaseConsole::Report(TEXT("Nessun database aperto. Uso: geo.Database.Info \"<cartella>\""), FColor::Yellow);
			return;
		}
		FGeoDatabaseInfo Info;
		FString Error;
		if (!UGeoDatabaseSubsystem::ReadDatabase(Folder, Info, Error))
		{
			GeoDatabaseConsole::Report(FString::Printf(TEXT("Errore: %s"), *Error), FColor::Red);
			return;
		}
		GeoDatabaseConsole::Report(FString::Printf(TEXT("Database '%s' (%s): %s"), *Info.Name, *Info.Created, *Info.Description));
		GeoDatabaseConsole::Report(FString::Printf(TEXT("  area: ovest %.4f sud %.4f est %.4f nord %.4f"), Info.West, Info.South, Info.East, Info.North),
			FColor::White);
		for (const FGeoDatabaseLayer& Layer : Info.Layers)
		{
			GeoDatabaseConsole::Report(FString::Printf(TEXT("  %-12s %8.1f MB  %s"), *Layer.Name, Layer.SizeMb, *Layer.Folder), FColor::White);
		}
	}));
