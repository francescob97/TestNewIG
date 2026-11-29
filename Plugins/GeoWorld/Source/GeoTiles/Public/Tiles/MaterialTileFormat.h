// =============================================================================
//  MaterialTileFormat.h -- Lettura delle tile dei materiali (.gmt), dei loro
//  indici e della piramide "bucata". STRATO: C++ PURO.
//
//  Il formato e' descritto per esteso in Pipeline/geoworld/matformat.py, che
//  e' anche chi lo scrive. In breve:
//
//      header   32 byte: "GWMT", versione, flag, livello, x, y, raster (256),
//               materiale (se la tile e' uniforme), byte del payload, riservato
//      payload  zlib di raster x raster byte: il materiale (MaterialClasses.h),
//               righe dal NORD, colonne dall'OVEST, come le quote e le immagini
//
//  LA PIRAMIDE BUCATA. Lo strato ha piu' livelli (dal 14, pixel da ~4,7 m, all'8,
//  tile da ~80 km), ma una tile uniforme uguale alla madre uniforme non c'e':
//  la madre la dice gia'. Il materiale di un punto e' quello della tile PIU'
//  FINE che esiste sopra di lui (FMaterialPyramid::FindFinest). Cosi' il mare
//  aperto costa qualche decina di tile.
//
//  LA DECOMPRESSIONE NON E' QUI, come per la vegetazione: in Unreal la fa
//  FCompression (NAME_Zlib), nei test la zlib di sistema.
// =============================================================================
#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "Tiles/MaterialClasses.h"
#include "Tiles/TileKey.h"
#include "Tiles/TilingScheme.h"

namespace GeoWorld::Tiles
{
	inline constexpr uint32_t MaterialTileMagic = 0x544D5747u;      // "GWMT" little-endian
	inline constexpr uint16_t MaterialTileVersion = 1;
	inline constexpr int32_t MaterialTileHeaderBytes = 32;
	inline constexpr int32_t MaterialRaster = 256;

	// Flag della tile (header e indice).
	inline constexpr uint16_t MaterialTileUniform = 1 << 0;   // tutta dello stesso materiale (nell'header)
	inline constexpr uint16_t MaterialTileWater = 1 << 1;     // c'e' acqua
	inline constexpr uint16_t MaterialTileRoads = 1 << 2;     // asfalto, cemento, sterrato, massicciata
	inline constexpr uint16_t MaterialTileRoofs = 1 << 3;     // tetti

	struct FMaterialTileHeader
	{
		uint16_t Version = 0;
		uint16_t Flags = 0;
		FTileKey Key;
		uint16_t Raster = 0;
		uint16_t Uniform = 0;
		uint32_t PayloadBytes = 0;

		size_t ExpectedPlainBytes() const { return static_cast<size_t>(Raster) * Raster; }
	};

	/** Una tile in memoria: un byte di materiale per pixel. */
	struct FMaterialTile
	{
		FTileKey Key;
		uint16_t Flags = 0;
		std::vector<uint8_t> Materials;   // MaterialRaster^2, righe dal nord

		bool IsValid() const { return Materials.size() == static_cast<size_t>(MaterialRaster) * MaterialRaster; }

		/** Il materiale nel punto (gradi); NoData fuori dalla tile. */
		uint8_t MaterialAt(double LatDeg, double LonDeg) const
		{
			if (!IsValid()) { return static_cast<uint8_t>(EMaterialClass::NoData); }
			const FTileBounds Bounds = GetTileBounds(Key.Level, Key.X, Key.Y);
			const double Span = TileSpanDeg(Key.Level);
			const double Column = std::floor((LonDeg - Bounds.West) / Span * MaterialRaster);
			const double Row = std::floor((Bounds.North - LatDeg) / Span * MaterialRaster);
			if (Column < 0.0 || Row < 0.0 || Column >= MaterialRaster || Row >= MaterialRaster)
			{
				return static_cast<uint8_t>(EMaterialClass::NoData);
			}
			return Materials[static_cast<size_t>(Row) * MaterialRaster + static_cast<size_t>(Column)];
		}

		size_t GetByteSize() const { return sizeof(FMaterialTile) + Materials.size(); }
	};

	namespace MaterialDetail
	{
		inline uint16_t ReadU16(const uint8_t* Data) { return static_cast<uint16_t>(Data[0] | (Data[1] << 8)); }
		inline uint32_t ReadU32(const uint8_t* Data)
		{
			return static_cast<uint32_t>(Data[0]) | (static_cast<uint32_t>(Data[1]) << 8)
			     | (static_cast<uint32_t>(Data[2]) << 16) | (static_cast<uint32_t>(Data[3]) << 24);
		}
	}

	/** Legge e VALIDA l'header (ExpectedKey: un file vecchio rimasto da un altro giro non passa). */
	inline bool ParseMaterialTileHeader(const uint8_t* Data, size_t Size, const FTileKey& ExpectedKey,
	                                    FMaterialTileHeader& Out, std::string& OutError)
	{
		using namespace MaterialDetail;
		if (!Data || Size < static_cast<size_t>(MaterialTileHeaderBytes))
		{
			OutError = "file troppo corto per l'header";
			return false;
		}
		if (ReadU32(Data) != MaterialTileMagic)
		{
			OutError = "non e' una tile dei materiali (magic)";
			return false;
		}
		Out.Version = ReadU16(Data + 4);
		Out.Flags = ReadU16(Data + 6);
		Out.Key = FTileKey{ ReadU32(Data + 8), ReadU32(Data + 12), ReadU32(Data + 16) };
		Out.Raster = ReadU16(Data + 20);
		Out.Uniform = ReadU16(Data + 22);
		Out.PayloadBytes = ReadU32(Data + 24);
		if (Out.Version != MaterialTileVersion)
		{
			OutError = "versione " + std::to_string(Out.Version) + ", attesa " + std::to_string(MaterialTileVersion);
			return false;
		}
		if (Out.Raster != MaterialRaster)
		{
			OutError = "raster di " + std::to_string(Out.Raster) + " pixel, atteso " + std::to_string(MaterialRaster);
			return false;
		}
		if (Out.Key != ExpectedKey)
		{
			OutError = "la tile dichiara una chiave diversa da quella del percorso";
			return false;
		}
		if (Size != static_cast<size_t>(MaterialTileHeaderBytes) + Out.PayloadBytes)
		{
			OutError = "dimensione del file incoerente con l'header (troncato?)";
			return false;
		}
		return true;
	}

	/** Interpreta il payload GIA' DECOMPRESSO. */
	inline bool DecodeMaterialTilePayload(const FMaterialTileHeader& Header, const uint8_t* Plain, size_t Size,
	                                      FMaterialTile& Out, std::string& OutError)
	{
		if (!Plain || Size != Header.ExpectedPlainBytes())
		{
			OutError = "payload di " + std::to_string(Size) + " byte, attesi " + std::to_string(Header.ExpectedPlainBytes());
			return false;
		}
		Out = FMaterialTile();
		Out.Key = Header.Key;
		Out.Flags = Header.Flags;
		Out.Materials.assign(Plain, Plain + Size);
		for (uint8_t& Material : Out.Materials)
		{
			// Un numero che non conosciamo (un dataset di una versione futura) non inventa proprieta'.
			if (Material >= MaterialClassCount) { Material = static_cast<uint8_t>(EMaterialClass::NoData); }
		}
		return true;
	}

	// =========================================================================
	//  L'indice di un livello
	// =========================================================================

	inline constexpr uint32_t MaterialIndexMagic = 0x494D5747u;     // "GWMI"

	struct FMaterialIndexEntry
	{
		uint32_t X = 0, Y = 0;
		uint16_t Flags = 0;
		uint16_t Uniform = 0;
		uint32_t Bytes = 0;
	};

	inline bool ParseMaterialIndex(const uint8_t* Data, size_t Size, uint32_t ExpectedLevel,
	                               std::vector<FMaterialIndexEntry>& Out, std::string& OutError)
	{
		using namespace MaterialDetail;
		Out.clear();
		constexpr size_t HeaderBytes = 16, RecordBytes = 16;
		if (!Data || Size < HeaderBytes || ReadU32(Data) != MaterialIndexMagic)
		{
			OutError = "non e' l'indice di un dataset dei materiali";
			return false;
		}
		const uint32_t Level = ReadU32(Data + 8);
		const uint32_t Count = ReadU32(Data + 12);
		if (Level != ExpectedLevel || Size != HeaderBytes + static_cast<size_t>(Count) * RecordBytes)
		{
			OutError = "indice incoerente (livello o dimensione)";
			return false;
		}
		Out.reserve(Count);
		for (uint32_t Index = 0; Index < Count; ++Index)
		{
			const uint8_t* Record = Data + HeaderBytes + static_cast<size_t>(Index) * RecordBytes;
			Out.push_back(FMaterialIndexEntry{ ReadU32(Record), ReadU32(Record + 4), ReadU16(Record + 8),
			                                   ReadU16(Record + 10), ReadU32(Record + 12) });
		}
		return true;
	}

	// =========================================================================
	//  La piramide bucata: quale tile dice il materiale di un punto
	// =========================================================================

	/**
	 * Le tile che esistono, livello per livello (dagli indici). FindFinest dice
	 * la tile piu' fine sopra un punto; se e' uniforme, l'indice da' gia' il
	 * materiale (UniformAt) e non serve leggere niente.
	 */
	class FMaterialPyramid
	{
	public:
		void Reset(uint32_t InMinLevel, uint32_t InMaxLevel)
		{
			MinLevel = InMinLevel;
			MaxLevel = InMaxLevel < InMinLevel ? InMinLevel : InMaxLevel;
			Levels.assign(MaxLevel - MinLevel + 1, {});
		}

		void Add(uint32_t Level, const FMaterialIndexEntry& Entry)
		{
			if (Level < MinLevel || Level > MaxLevel) { return; }
			Levels[Level - MinLevel].Tiles.insert(Pack(Entry.X, Entry.Y));
			if (Entry.Flags & MaterialTileUniform)
			{
				Levels[Level - MinLevel].Uniform.insert(Pack(Entry.X, Entry.Y) | (static_cast<uint64_t>(Entry.Uniform) << 56));
			}
		}

		bool Has(uint32_t Level, uint32_t X, uint32_t Y) const
		{
			return Level >= MinLevel && Level <= MaxLevel && Levels[Level - MinLevel].Tiles.count(Pack(X, Y)) > 0;
		}

		/** La tile piu' fine che esiste sopra il punto; false se nessuna (fuori dal dataset). */
		bool FindFinest(double LatDeg, double LonDeg, FTileKey& Out) const
		{
			for (uint32_t Level = MaxLevel + 1; Level-- > MinLevel;)
			{
				uint32_t X = 0, Y = 0;
				if (!CellForLonLat(Level, LonDeg, LatDeg, X, Y)) { continue; }
				if (Has(Level, X, Y))
				{
					Out = FTileKey{ Level, X, Y };
					return true;
				}
			}
			return false;
		}

		/** Se la tile e' uniforme, il suo materiale (dall'indice); altrimenti -1. */
		int32_t UniformAt(const FTileKey& Key) const
		{
			if (Key.Level < MinLevel || Key.Level > MaxLevel) { return -1; }
			const auto& Uniform = Levels[Key.Level - MinLevel].Uniform;
			for (uint64_t Material = 0; Material < static_cast<uint64_t>(MaterialClassCount); ++Material)
			{
				if (Uniform.count(Pack(Key.X, Key.Y) | (Material << 56)) > 0) { return static_cast<int32_t>(Material); }
			}
			return -1;
		}

		uint32_t GetMinLevel() const { return MinLevel; }
		uint32_t GetMaxLevel() const { return MaxLevel; }

	private:
		struct FLevel
		{
			std::unordered_set<uint64_t> Tiles;
			std::unordered_set<uint64_t> Uniform;     // x, y e il materiale negli 8 bit alti
		};

		static uint64_t Pack(uint32_t X, uint32_t Y) { return (static_cast<uint64_t>(Y) << 28) | X; }

		static bool CellForLonLat(uint32_t Level, double LonDeg, double LatDeg, uint32_t& OutX, uint32_t& OutY)
		{
			const double Span = TileSpanDeg(Level);
			const double X = std::floor((LonDeg + 180.0) / Span);
			const double Y = std::floor((90.0 - LatDeg) / Span);
			if (X < 0.0 || Y < 0.0 || X >= static_cast<double>(TilesX(Level)) || Y >= static_cast<double>(TilesY(Level))) { return false; }
			OutX = static_cast<uint32_t>(X);
			OutY = static_cast<uint32_t>(Y);
			return true;
		}

		uint32_t MinLevel = 0, MaxLevel = 0;
		std::vector<FLevel> Levels;
	};
}
