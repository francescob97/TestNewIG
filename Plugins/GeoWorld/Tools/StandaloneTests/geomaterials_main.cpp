// =============================================================================
//  Test dei materiali (i sensori), senza Unreal: il formato .gmt (un file
//  scritto dalla pipeline vera), la tabella delle proprieta', l'indice, la
//  piramide bucata (la tile piu' fine sopra un punto).
//
//  La decompressione zlib qui la fa la zlib di sistema; in Unreal FCompression.
// =============================================================================
#include "Tiles/MaterialTileFormat.h"

#include <zlib.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace GeoWorld;
using Tiles::EMaterialClass;
using Tiles::FTileKey;

static int GPassed = 0, GFailed = 0;

static void Check(bool bCondition, const std::string& What, const std::string& Detail = {})
{
	(bCondition ? GPassed : GFailed)++;
	std::printf("  [%s] %s%s%s\n", bCondition ? " ok " : "FAIL", What.c_str(),
		Detail.empty() ? "" : "  -> ", Detail.c_str());
}

static void Section(const char* Title) { std::printf("\n== %s ==\n", Title); }

static std::string Fmt(const char* Format, double A, double B = 0.0)
{
	char Buffer[200];
	std::snprintf(Buffer, sizeof(Buffer), Format, A, B);
	return Buffer;
}

static uint8_t Id(EMaterialClass Material) { return static_cast<uint8_t>(Material); }

static const Tiles::FMaterialProperties& Props(EMaterialClass Material) { return Tiles::GetMaterialProperties(Id(Material)); }

// ===========================================================================
static void TestTable()
{
	Section("1. La tabella delle proprieta'");

	Check(std::string(Tiles::MaterialTable[Id(EMaterialClass::Asphalt)].Name) == "Asphalt"
		&& std::string(Tiles::MaterialTable[Id(EMaterialClass::Moss)].Name) == "Moss",
		"le righe della tabella sono nell'ordine dell'enum");
	bool bSane = true;
	for (int32_t Index = 0; Index < Tiles::MaterialClassCount; ++Index)
	{
		const auto& P = Tiles::MaterialTable[Index];
		if (P.Emissivity <= 0.0 || P.Emissivity > 1.0 || P.Albedo < 0.0 || P.Albedo > 1.0 || P.Nir < 0.0 || P.Nir > 1.0
			|| P.Conductivity <= 0.0 || P.Density <= 0.0 || P.HeatCapacity <= 0.0 || P.Evaporation < 0.0 || P.Evaporation > 1.0)
		{
			bSane = false;
		}
	}
	Check(bSane, "ogni proprieta' sta nel suo intervallo fisico");
	Check(Props(EMaterialClass::RoofMetal).Emissivity < 0.5 && Props(EMaterialClass::Sea).Emissivity > 0.95,
		"la lamiera emette poco (riflette il cielo freddo), l'acqua quasi come un corpo nero");
	Check(Props(EMaterialClass::Forest).Nir > Props(EMaterialClass::Asphalt).Nir * 3.0,
		"nel vicino infrarosso il bosco e' chiaro, l'asfalto scuro (i visori notturni)");
	const double Sea = Props(EMaterialClass::Sea).ThermalInertia(), Rock = Props(EMaterialClass::Rock).ThermalInertia();
	const double Asphalt = Props(EMaterialClass::Asphalt).ThermalInertia(), Sand = Props(EMaterialClass::Sand).ThermalInertia();
	const double Snow = Props(EMaterialClass::Snow).ThermalInertia();
	Check(Sea > Rock && Rock > Asphalt && Asphalt > Sand && Sand > Snow,
		"l'inerzia termica: mare > roccia > asfalto > sabbia > neve", Fmt("asfalto %.0f, sabbia %.0f", Asphalt, Sand));
	Check(Props(EMaterialClass::Urban).RadarDb > Props(EMaterialClass::Grass).RadarDb
		&& Props(EMaterialClass::Sea).RadarDb < Props(EMaterialClass::Asphalt).RadarDb + 0.1,
		"al radar la citta' brilla, l'acqua calma e' scura");
	Check(std::string(Tiles::GetMaterialProperties(200).Name) == "NoData" && Tiles::IsWaterMaterial(Id(EMaterialClass::FreshWater))
		&& !Tiles::IsWaterMaterial(Id(EMaterialClass::Wetland)), "un numero sconosciuto e' NoData; l'acqua si riconosce");
}

// ===========================================================================
static bool ReadFile(const char* Path, std::vector<uint8_t>& Out)
{
	std::ifstream File(Path, std::ios::binary);
	if (!File) { return false; }
	Out.assign(std::istreambuf_iterator<char>(File), std::istreambuf_iterator<char>());
	return true;
}

static bool Inflate(const uint8_t* Data, size_t Size, size_t Expected, std::vector<uint8_t>& Out)
{
	Out.assign(Expected, 0);
	uLongf Length = static_cast<uLongf>(Expected);
	return uncompress(Out.data(), &Length, Data, static_cast<uLong>(Size)) == Z_OK && Length == Expected;
}

static void TestFixture(const char* Path)
{
	Section("2. Una tile scritta dalla pipeline (14/17083/4089, Torino)");
	std::vector<uint8_t> Blob;
	if (!Path || !ReadFile(Path, Blob))
	{
		Check(false, "la fixture si apre", Path ? Path : "(nessun percorso)");
		return;
	}
	const FTileKey Key{ 14, 17083, 4089 };
	Tiles::FMaterialTileHeader Header;
	std::string Error;
	const bool bHeader = Tiles::ParseMaterialTileHeader(Blob.data(), Blob.size(), Key, Header, Error);
	Check(bHeader, "l'header si legge", Error);
	if (!bHeader) { return; }
	Check((Header.Flags & Tiles::MaterialTileWater) && (Header.Flags & Tiles::MaterialTileRoads)
		&& (Header.Flags & Tiles::MaterialTileRoofs) && !(Header.Flags & Tiles::MaterialTileUniform),
		"i flag: acqua, strade, tetti, non uniforme");
	std::vector<uint8_t> Plain;
	const bool bInflated = Inflate(Blob.data() + Tiles::MaterialTileHeaderBytes, Header.PayloadBytes, Header.ExpectedPlainBytes(), Plain);
	Check(bInflated, "il payload si decomprime (65536 byte)");
	if (!bInflated) { return; }
	Tiles::FMaterialTile Tile;
	Check(Tiles::DecodeMaterialTilePayload(Header, Plain.data(), Plain.size(), Tile, Error), "il payload si interpreta", Error);

	auto At = [&Tile](int32_t Row, int32_t Column) { return Tile.Materials[static_cast<size_t>(Row) * Tiles::MaterialRaster + Column]; };
	Check(At(0, 0) == Id(EMaterialClass::Rock) && At(10, 10) == Id(EMaterialClass::Forest) && At(110, 50) == Id(EMaterialClass::FreshWater)
		&& At(60, 201) == Id(EMaterialClass::Asphalt) && At(40, 160) == Id(EMaterialClass::RoofTiles) && At(200, 150) == Id(EMaterialClass::Grass),
		"i pixel: roccia, bosco, fiume, strada, tetto, prato (righe dal nord, colonne dall'ovest)");

	const Tiles::FTileBounds Bounds = Tiles::GetTileBounds(14, 17083, 4089);
	const double Span = Tiles::TileSpanDeg(14);
	const double RiverLat = Bounds.North - (110.5 / 256.0) * Span, RiverLon = Bounds.West + (50.5 / 256.0) * Span;
	const double RoofLat = Bounds.North - (40.5 / 256.0) * Span, RoofLon = Bounds.West + (160.5 / 256.0) * Span;
	Check(Tile.MaterialAt(RiverLat, RiverLon) == Id(EMaterialClass::FreshWater) && Tile.MaterialAt(RoofLat, RoofLon) == Id(EMaterialClass::RoofTiles),
		"MaterialAt dai gradi: il fiume e il tetto");
	Check(Tile.MaterialAt(Bounds.North + 0.001, RiverLon) == Id(EMaterialClass::NoData), "fuori dalla tile: NoData");

	// Le cose che un file non deve poter fare.
	Check(!Tiles::ParseMaterialTileHeader(Blob.data(), Blob.size(), FTileKey{ 14, 17083, 4090 }, Header, Error),
		"una chiave diversa dal percorso si rifiuta", Error);
	Check(!Tiles::ParseMaterialTileHeader(Blob.data(), Blob.size() - 1, Key, Header, Error), "un file troncato si rifiuta", Error);
	std::vector<uint8_t> Bad = Blob;
	Bad[0] = 'X';
	Check(!Tiles::ParseMaterialTileHeader(Bad.data(), Bad.size(), Key, Header, Error), "un altro magic si rifiuta", Error);
	std::vector<uint8_t> Future = Plain;
	Future[5] = 250;
	Tiles::FMaterialTileHeader Good;
	Tiles::ParseMaterialTileHeader(Blob.data(), Blob.size(), Key, Good, Error);
	Tiles::DecodeMaterialTilePayload(Good, Future.data(), Future.size(), Tile, Error);
	Check(Tile.Materials[5] == Id(EMaterialClass::NoData), "un materiale sconosciuto (di una versione futura) diventa NoData");
}

// ===========================================================================
static void PutU32(std::vector<uint8_t>& Out, uint32_t Value)
{
	for (int Shift = 0; Shift < 32; Shift += 8) { Out.push_back(static_cast<uint8_t>(Value >> Shift)); }
}

static void PutU16(std::vector<uint8_t>& Out, uint16_t Value)
{
	Out.push_back(static_cast<uint8_t>(Value));
	Out.push_back(static_cast<uint8_t>(Value >> 8));
}

static std::vector<uint8_t> MakeIndex(uint32_t Level, const std::vector<Tiles::FMaterialIndexEntry>& Entries)
{
	std::vector<uint8_t> Out = { 'G', 'W', 'M', 'I' };
	PutU16(Out, 1);
	PutU16(Out, 0);
	PutU32(Out, Level);
	PutU32(Out, static_cast<uint32_t>(Entries.size()));
	for (const auto& Entry : Entries)
	{
		PutU32(Out, Entry.X);
		PutU32(Out, Entry.Y);
		PutU16(Out, Entry.Flags);
		PutU16(Out, Entry.Uniform);
		PutU32(Out, Entry.Bytes);
	}
	return Out;
}

static void TestPyramid()
{
	Section("3. L'indice e la piramide bucata");
	// Il golfo: al livello 8 una tile di mare uniforme; al 12 una tile di costa;
	// al 14 una tile con la strada. Dove non c'e' niente di piu' fine vale la madre.
	const double CoastLat = 40.83, CoastLon = 14.25;
	uint32_t X8 = 0, Y8 = 0, X12 = 0, Y12 = 0, X14 = 0, Y14 = 0;
	Tiles::TileForLonLat(8, CoastLon, CoastLat, X8, Y8);
	Tiles::TileForLonLat(12, CoastLon, CoastLat, X12, Y12);
	Tiles::TileForLonLat(14, CoastLon, CoastLat, X14, Y14);

	const std::vector<uint8_t> Index8 = MakeIndex(8, { { X8, Y8, Tiles::MaterialTileUniform | Tiles::MaterialTileWater, Id(EMaterialClass::Sea), 99 } });
	const std::vector<uint8_t> Index12 = MakeIndex(12, { { X12, Y12, Tiles::MaterialTileWater, 0, 1000 } });
	const std::vector<uint8_t> Index14 = MakeIndex(14, { { X14, Y14, Tiles::MaterialTileRoads, 0, 2000 } });
	std::vector<Tiles::FMaterialIndexEntry> Entries8, Entries12, Entries14;
	std::string Error;
	const bool bParsed = Tiles::ParseMaterialIndex(Index8.data(), Index8.size(), 8, Entries8, Error)
		&& Tiles::ParseMaterialIndex(Index12.data(), Index12.size(), 12, Entries12, Error)
		&& Tiles::ParseMaterialIndex(Index14.data(), Index14.size(), 14, Entries14, Error);
	Check(bParsed && Entries8.size() == 1 && Entries8[0].Uniform == Id(EMaterialClass::Sea) && Entries14[0].Bytes == 2000,
		"gli indici si leggono (con il materiale delle uniformi)", Error);
	std::vector<Tiles::FMaterialIndexEntry> Wrong;
	Check(!Tiles::ParseMaterialIndex(Index8.data(), Index8.size(), 9, Wrong, Error), "l'indice di un altro livello si rifiuta");

	Tiles::FMaterialPyramid Pyramid;
	Pyramid.Reset(8, 14);
	for (const auto& Entry : Entries8) { Pyramid.Add(8, Entry); }
	for (const auto& Entry : Entries12) { Pyramid.Add(12, Entry); }
	for (const auto& Entry : Entries14) { Pyramid.Add(14, Entry); }

	FTileKey Found;
	Check(Pyramid.FindFinest(CoastLat, CoastLon, Found) && Found == FTileKey{ 14, X14, Y14 }, "sopra la strada: la tile del 14");
	const Tiles::FTileBounds Coast = Tiles::GetTileBounds(12, X12, Y12);
	const double OtherLon = Coast.West + 0.001, OtherLat = Coast.North - 0.001;
	Check(Pyramid.FindFinest(OtherLat, OtherLon, Found) && Found.Level == 12, "altrove sulla costa: la tile del 12");
	const Tiles::FTileBounds Gulf = Tiles::GetTileBounds(8, X8, Y8);
	const double SeaLat = Gulf.South + 0.01, SeaLon = Gulf.East - 0.01;
	Check(Pyramid.FindFinest(SeaLat, SeaLon, Found) && Found.Level == 8 && Pyramid.UniformAt(Found) == Id(EMaterialClass::Sea),
		"in mare aperto: la tile del livello 8, uniforme, mare (senza leggerla)");
	Check(Pyramid.UniformAt(FTileKey{ 12, X12, Y12 }) == -1, "la tile di costa non e' uniforme");
	Check(!Pyramid.FindFinest(45.0, 7.0, Found), "fuori dal dataset: niente");
}

int main(int Argc, char** Argv)
{
	TestTable();
	TestFixture(Argc > 1 ? Argv[1] : nullptr);
	TestPyramid();
	std::printf("\n RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	return GFailed == 0 ? 0 : 1;
}
