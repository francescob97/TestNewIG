// =============================================================================
//  GeoDatabaseSubsystem.h -- Un database intero con un comando. STRATO: UNREAL.
//
//  "geoworld database" costruisce in una cartella tutti gli strati (terreno,
//  ortofoto, strade, acqua, vegetazione, edifici, materiali) e un elenco,
//  database.json. Qui lo si legge e si apre ogni strato con il suo comando di
//  sempre (geo.Terrain.Demo, geo.Imagery.Open, geo.Roads.Open...), nell'ordine
//  giusto: prima il terreno, su cui gli altri si appoggiano.
//
//      geo.Database.Open "D:/GeoWorld/Pipeline/dataset/esempio"
//      geo.Database.Info
//
//  E all'inizio del Play, se Project Settings -> Plugins -> GeoWorld ->
//  Database On Start dice una cartella.
//
//  docs/database-design.md spiega le scelte; docs/manuale/26-database.md come
//  si costruisce un database.
// =============================================================================
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "GeoDatabaseSubsystem.generated.h"

/** Uno strato di un database: il nome (terreno, ortofoto...), la cartella, il tipo, quanto pesa. */
struct FGeoDatabaseLayer
{
	FString Name;
	FString Folder;
	FString Kind;
	double SizeMb = 0.0;
};

/** Quello che dice database.json. */
struct FGeoDatabaseInfo
{
	FString Name;
	FString Description;
	FString Created;
	double West = 0.0, South = 0.0, East = 0.0, North = 0.0;
	/** Nell'ordine in cui si aprono. */
	TArray<FGeoDatabaseLayer> Layers;
};

UCLASS()
class GEORENDER_API UGeoDatabaseSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& PlayWorld) override;

	/**
	 * La cartella intera. Un percorso relativo ("Database/esempio", quello che mette
	 * pacchetto-unreal) si legge dalla cartella del PROGETTO, cosi' il progetto si puo'
	 * spostare dove si vuole; se li' non c'e', dalla cartella di lavoro.
	 */
	static FString ResolveFolder(const FString& Folder);

	/** Legge database.json di una cartella. */
	static bool ReadDatabase(const FString& Folder, FGeoDatabaseInfo& Out, FString& OutError);

	/** Il comando che apre uno strato (vuoto: lo strato non ha ancora chi lo usa, come i materiali). */
	static FString OpenCommandFor(const FString& LayerName);

	/** Apre tutti gli strati. OutLines: una riga per strato, per la console. */
	bool OpenDatabase(const FString& Folder, TArray<FString>& OutLines, FString& OutError);

	/** La cartella del database aperto per ultimo (vuota se nessuno). */
	const FString& GetOpenFolder() const { return OpenFolder; }

private:
	FString OpenFolder;
};
