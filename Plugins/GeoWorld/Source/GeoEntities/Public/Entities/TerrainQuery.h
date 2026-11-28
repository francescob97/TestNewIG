// =============================================================================
//  TerrainQuery.h -- Le domande al terreno: quanto e' alto qui, quanto sono
//  sopra, che cosa colpisce questo segmento. STRATO: C++ PURO.
//
//  Le fa CIGI (HAT/HOT: Height Above / Of Terrain; la linea di vista), le
//  fanno le collisioni (un aereo nel terreno) e i sensori. Il terreno e'
//  quello DISEGNATO (le auto appoggiate, gli alberi), che chi chiama passa
//  come una funzione: "la quota del suolo (ellissoidica, m) a questa
//  latitudine e longitudine, se c'e'".
//
//  Il segmento contro il terreno: si cammina lungo il segmento a passi
//  (piu' corti delle maglie del terreno), si guarda quando il punto passa
//  sotto il suolo e si stringe con la bisezione. Un dente piu' stretto del
//  passo puo' sfuggire: il passo lo sceglie chi chiama.
//
//  La NORMALE del terreno in un punto: dalle quote a nord, sud, est, ovest
//  (le differenze finite), negli assi locali (est, nord, alto), poi in ECEF.
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>

#include "Geo/Ellipsoid.h"
#include "Geo/GeoTypes.h"

namespace GeoWorld::Entities
{
	/** La quota del suolo (ellissoidica, m) in un punto (gradi), se c'e'. */
	using FGroundSampler = std::function<bool(double LatDeg, double LonDeg, double& OutHeightM)>;

	struct FTerrainHit
	{
		Core::FEcef Point;
		/** Il parametro sul segmento (0 inizio, 1 fine) e la distanza dall'inizio, m. */
		double T = 0.0;
		double DistanceM = 0.0;
		/** La normale del terreno li' (ECEF, versore). */
		Core::FEcef Normal;
	};

	/** La quota del punto sopra il suolo sotto di lui, m. False se il suolo li' non c'e'. */
	inline bool HeightAboveTerrain(const Core::FEcef& Point, const FGroundSampler& Ground, double& OutM)
	{
		const Core::FGeodetic G = Core::EcefToGeodetic(Point);
		double H = 0.0;
		if (!Ground || !Ground(G.LatRad / Core::DegToRad, G.LonRad / Core::DegToRad, H)) { return false; }
		OutM = G.HeightM - H;
		return true;
	}

	/** La normale del terreno (ECEF) dalle quote a +-Step metri a nord e a est. Se il suolo manca, l'alto locale. */
	inline Core::FEcef TerrainNormal(double LatRad, double LonRad, const FGroundSampler& Ground, double StepM)
	{
		const double SinLat = std::sin(LatRad), CosLat = std::cos(LatRad), SinLon = std::sin(LonRad), CosLon = std::cos(LonRad);
		const Core::FEcef East{ -SinLon, CosLon, 0.0 };
		const Core::FEcef North{ -SinLat * CosLon, -SinLat * SinLon, CosLat };
		const Core::FEcef Up{ CosLat * CosLon, CosLat * SinLon, SinLat };
		const double Step = std::max(0.5, StepM);
		// Gradi per metro: lungo il meridiano e lungo il parallelo (la sfera basta per un passo di metri).
		const double DegPerM = 1.0 / (Core::DegToRad * 6371000.0);
		const double LatDeg = LatRad / Core::DegToRad, LonDeg = LonRad / Core::DegToRad;
		const double DLon = DegPerM / std::max(0.01, CosLat);
		double HN = 0.0, HS = 0.0, HE = 0.0, HW = 0.0;
		if (!Ground || !Ground(LatDeg + Step * DegPerM, LonDeg, HN) || !Ground(LatDeg - Step * DegPerM, LonDeg, HS)
			|| !Ground(LatDeg, LonDeg + Step * DLon, HE) || !Ground(LatDeg, LonDeg - Step * DLon, HW))
		{
			return Up;
		}
		const double DzDn = (HN - HS) / (2.0 * Step), DzDe = (HE - HW) / (2.0 * Step);
		Core::FEcef N = East * (-DzDe) + North * (-DzDn) + Up;
		const double L = N.Length();
		return N * (1.0 / L);
	}

	/**
	 * Il primo punto in cui il segmento A-B entra nel terreno. Un segmento
	 * che parte gia' sotto il suolo lo colpisce subito (T = 0). Dove il suolo
	 * non c'e' (tile non ancora caricate) non si colpisce niente.
	 */
	inline bool SegmentTerrain(const Core::FEcef& A, const Core::FEcef& B, const FGroundSampler& Ground, double StepM, FTerrainHit& Out)
	{
		if (!Ground) { return false; }
		const Core::FEcef D = B - A;
		const double Length = D.Length();
		const int Steps = std::clamp(static_cast<int>(std::ceil(Length / std::max(0.5, StepM))), 1, 20000);
		// Quanto il punto al parametro T sta sopra il suolo (+infinito dove il suolo non c'e').
		const auto Above = [&](double T, bool& bKnown) -> double
		{
			const Core::FGeodetic G = Core::EcefToGeodetic(A + D * T);
			double H = 0.0;
			bKnown = Ground(G.LatRad / Core::DegToRad, G.LonRad / Core::DegToRad, H);
			return bKnown ? G.HeightM - H : 1e30;
		};
		bool bKnown = false;
		double PreviousT = 0.0;
		const double Start = Above(0.0, bKnown);
		double HitT = -1.0;
		if (bKnown && Start <= 0.0) { HitT = 0.0; }
		for (int I = 1; I <= Steps && HitT < 0.0; ++I)
		{
			const double T = static_cast<double>(I) / Steps;
			const double Now = Above(T, bKnown);
			if (bKnown && Now <= 0.0)
			{
				// Fra PreviousT (sopra) e T (sotto): la bisezione.
				double Lo = PreviousT, Hi = T;
				for (int K = 0; K < 40; ++K)
				{
					const double Mid = 0.5 * (Lo + Hi);
					bool bMid = false;
					if (Above(Mid, bMid) <= 0.0 && bMid) { Hi = Mid; } else { Lo = Mid; }
				}
				HitT = Hi;
			}
			PreviousT = T;
		}
		if (HitT < 0.0) { return false; }
		Out.T = HitT;
		Out.DistanceM = Length * HitT;
		Out.Point = A + D * HitT;
		const Core::FGeodetic G = Core::EcefToGeodetic(Out.Point);
		Out.Normal = TerrainNormal(G.LatRad, G.LonRad, Ground, std::max(1.0, 0.5 * StepM));
		return true;
	}
}
