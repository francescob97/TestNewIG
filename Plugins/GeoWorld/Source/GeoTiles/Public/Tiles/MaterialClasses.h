// =============================================================================
//  MaterialClasses.h -- I materiali del suolo, per i sensori. STRATO: C++ PURO.
//
//  Ogni pixel di una tile dei materiali (.gmt) dice di che cosa e' fatto il
//  suolo li': asfalto, tetto di lamiera, mare, bosco, roccia... E ogni
//  materiale ha le proprieta' che servono a un sensore:
//
//    emissivita'   infrarosso termico (8-14 um): quanto irraggia rispetto a un
//                  corpo nero. La lamiera (0,35) "riflette il cielo" e sembra
//                  fredda; l'acqua e la vegetazione (0,98) quasi nere;
//    albedo        quanta luce del sole riflette (il resto lo scalda);
//    nir           riflettanza nel vicino infrarosso (~850 nm): i visori
//                  notturni vedono chiari gli alberi e scuro l'asfalto;
//    k, rho, c     conducibilita', densita', calore specifico: l'inerzia
//                  termica sqrt(k rho c) dice quanto la superficie tarda a
//                  scaldarsi e a raffreddarsi (l'acqua: quella EFFICACE, del
//                  rimescolamento);
//    strato        lo spessore che scalda (0 = suolo profondo): una lamiera di
//                  1 mm segue l'aria in pochi minuti, un tetto di tegole in
//                  un'ora, una strada in mezza giornata;
//    evaporazione  0..1: quanta acqua puo' evaporare (la vegetazione e il
//                  suolo bagnato restano freschi di giorno);
//    radar         retrodiffusione in banda X a ~35 gradi, dB: le citta'
//                  brillano, l'acqua calma e' nera.
//
//  I VALORI sono tipici di letteratura, arrotondati: danno a ogni materiale il
//  comportamento giusto RISPETTO agli altri, e vanno tarati con un sensore
//  vero (Pipeline/geoworld/matclasses.py spiega da dove vengono).
//
//  I NUMERI SONO UN CONTRATTO CON LA PIPELINE
//  Stanno nelle tile su disco, scritti da Pipeline/geoworld/matclasses.py. Un
//  test Python (tests/test_materials.py) legge QUESTO file e confronta ogni
//  numero dell'enum e ogni riga della tabella con quella Python. Per questo il
//  formato delle righe e' rigido: "Nome = numero," nell'enum, e
//  { "Nome", nove numeri } nella tabella, una per riga.
// =============================================================================
#pragma once

#include <cmath>
#include <cstdint>

namespace GeoWorld::Tiles
{
	enum class EMaterialClass : uint8_t
	{
		NoData = 0,               // fuori dalla mappa, o la mappa non lo sa
		Sea = 1,                  // mare
		FreshWater = 2,           // laghi, fiumi, canali
		Asphalt = 3,              // asfalto: strade, piazzali, piste
		Concrete = 4,             // cemento, lastricato
		Unpaved = 5,              // sterrato, ghiaia, carrareccia
		Ballast = 6,              // massicciata delle ferrovie (con i binari)
		RoofTiles = 7,            // tetto di tegole (laterizio)
		RoofFlat = 8,             // tetto piano: cemento, guaina, ghiaietto
		RoofMetal = 9,            // tetto di lamiera: capannoni, stalle, pensiline
		Urban = 10,               // costruito misto: cortili, piazze, vie strette
		Forest = 11,              // bosco
		Shrubs = 12,              // arbusti, macchia
		Grass = 13,               // prato, pascolo
		Crops = 14,               // campi coltivati
		BareSoil = 15,            // suolo nudo
		Rock = 16,                // roccia
		Sand = 17,                // sabbia, spiaggia
		Snow = 18,                // neve e ghiaccio perenni
		Wetland = 19,             // zona umida
		Moss = 20,                // muschi e licheni (alta quota)
	};

	inline constexpr int32_t MaterialClassCount = 21;

	/** Le proprieta' di un materiale per i sensori (vedi in cima). */
	struct FMaterialProperties
	{
		const char* Name;
		double Emissivity;      // infrarosso termico, 8-14 um
		double Albedo;          // riflettanza solare
		double Nir;             // riflettanza a ~850 nm (visori notturni)
		double Conductivity;    // W/(m K)
		double Density;         // kg/m3
		double HeatCapacity;    // J/(kg K)
		double LayerM;          // spessore dello strato che scalda, m (0 = suolo profondo)
		double Evaporation;     // 0..1
		double RadarDb;         // banda X, ~35 gradi, dB

		/** sqrt(k rho c), J/(m2 K s^0.5). */
		double ThermalInertia() const { return std::sqrt(Conductivity * Density * HeatCapacity); }
	};

	inline constexpr FMaterialProperties MaterialTable[MaterialClassCount] =
	{
		//  nome          emiss.  albedo     nir       k     rho       c  strato m   evap.  radar dB
		{ "NoData",        0.95,    0.15,     0.2,     1.0,  2000.0,   900.0,     0.0,     0.0,   -15.0 },
		{ "Sea",           0.98,    0.06,    0.02,   100.0,  1025.0,  3990.0,     0.0,     1.0,   -22.0 },
		{ "FreshWater",    0.98,    0.06,    0.02,    30.0,  1000.0,  4186.0,     0.0,     1.0,   -22.0 },
		{ "Asphalt",       0.95,    0.08,     0.1,    0.75,  2300.0,   920.0,     0.0,     0.0,   -20.0 },
		{ "Concrete",      0.92,     0.3,    0.35,     1.4,  2300.0,   880.0,     0.0,     0.0,   -15.0 },
		{ "Unpaved",       0.93,     0.2,    0.28,     0.7,  1800.0,   840.0,     0.0,    0.05,   -12.0 },
		{ "Ballast",        0.9,    0.18,    0.25,     0.9,  1700.0,   840.0,     0.0,     0.0,    -8.0 },
		{ "RoofTiles",     0.91,     0.3,    0.45,     0.8,  1900.0,   840.0,    0.02,     0.0,    -6.0 },
		{ "RoofFlat",      0.92,     0.2,    0.25,     1.0,  2000.0,   900.0,     0.2,     0.0,    -8.0 },
		{ "RoofMetal",     0.35,    0.45,    0.45,    50.0,  7800.0,   450.0,   0.001,     0.0,     3.0 },
		{ "Urban",         0.93,    0.15,     0.2,     1.0,  2100.0,   880.0,     0.0,    0.05,    -3.0 },
		{ "Forest",        0.98,    0.12,     0.4,     0.4,   900.0,  2500.0,    0.05,     0.8,    -8.0 },
		{ "Shrubs",        0.97,    0.15,     0.3,     0.4,  1200.0,  2000.0,    0.05,     0.5,   -10.0 },
		{ "Grass",         0.98,    0.22,    0.45,     0.8,  1500.0,  1500.0,     0.0,     0.6,   -13.0 },
		{ "Crops",         0.97,     0.2,    0.45,     0.8,  1500.0,  1400.0,     0.0,     0.6,   -11.0 },
		{ "BareSoil",      0.93,     0.2,     0.3,     0.6,  1600.0,   850.0,     0.0,    0.15,   -14.0 },
		{ "Rock",          0.91,    0.25,     0.3,     2.5,  2600.0,   800.0,     0.0,     0.0,    -9.0 },
		{ "Sand",          0.92,    0.35,    0.45,     0.3,  1600.0,   800.0,     0.0,    0.02,   -18.0 },
		{ "Snow",          0.99,    0.75,     0.8,     0.2,   300.0,  2090.0,     0.0,     0.0,   -12.0 },
		{ "Wetland",       0.98,    0.12,     0.3,     1.2,  1900.0,  1500.0,     0.0,     0.9,   -12.0 },
		{ "Moss",          0.97,    0.15,     0.3,     0.5,  1200.0,  1500.0,     0.0,     0.4,   -12.0 },
	};

	/** Le proprieta' di un materiale; quelle di NoData per un numero sconosciuto (un dataset di una versione futura). */
	inline const FMaterialProperties& GetMaterialProperties(uint8_t Material)
	{
		return MaterialTable[Material < MaterialClassCount ? Material : 0];
	}

	inline bool IsWaterMaterial(uint8_t Material)
	{
		return Material == static_cast<uint8_t>(EMaterialClass::Sea) || Material == static_cast<uint8_t>(EMaterialClass::FreshWater);
	}

	/** Il nome italiano, per le stampe. */
	inline const char* MaterialName(uint8_t Material)
	{
		switch (static_cast<EMaterialClass>(Material))
		{
		case EMaterialClass::Sea: return "mare";
		case EMaterialClass::FreshWater: return "acqua dolce";
		case EMaterialClass::Asphalt: return "asfalto";
		case EMaterialClass::Concrete: return "cemento";
		case EMaterialClass::Unpaved: return "sterrato";
		case EMaterialClass::Ballast: return "massicciata";
		case EMaterialClass::RoofTiles: return "tetto di tegole";
		case EMaterialClass::RoofFlat: return "tetto piano";
		case EMaterialClass::RoofMetal: return "tetto di lamiera";
		case EMaterialClass::Urban: return "costruito";
		case EMaterialClass::Forest: return "bosco";
		case EMaterialClass::Shrubs: return "arbusti";
		case EMaterialClass::Grass: return "prato";
		case EMaterialClass::Crops: return "campi";
		case EMaterialClass::BareSoil: return "suolo nudo";
		case EMaterialClass::Rock: return "roccia";
		case EMaterialClass::Sand: return "sabbia";
		case EMaterialClass::Snow: return "neve";
		case EMaterialClass::Wetland: return "zona umida";
		case EMaterialClass::Moss: return "muschi";
		default: return "nessun dato";
		}
	}
}
