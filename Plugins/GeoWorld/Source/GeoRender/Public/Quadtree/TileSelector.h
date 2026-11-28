// =============================================================================
//  TileSelector.h -- Attraversamento del quadtree e scelta del livello.
//  STRATO: C++ PURO.
// =============================================================================
#pragma once

#include "Quadtree/Culling.h"
#include "Quadtree/QuadtreeTypes.h"
#include "Tiles/TilingScheme.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace GeoWorld::Quadtree
{
	/**
	 * Cio' che il selettore ha bisogno di sapere sul dataset, senza conoscerlo.
	 *
	 * Tenere questa interfaccia astratta e' cio' che permette di testare la
	 * selezione con un dataset finto, deterministico, senza toccare il disco ne'
	 * Unreal: i test possono costruire una piramide immaginaria e verificare che
	 * l'attraversamento faccia esattamente quello che deve.
	 */
	class ITileAvailability
	{
	public:
		virtual ~ITileAvailability() = default;

		/** La tile esiste nel dataset? Deve rispondere SENZA toccare il disco. */
		virtual bool TileExists(const FTileKey& Key) const = 0;

		/** Intervallo di quote della tile, dall'indice. Serve al volume di contenimento. */
		virtual bool GetHeightRange(const FTileKey& Key, double& OutMin, double& OutMax) const = 0;

		/** La tile e' gia' in memoria e disegnabile? */
		virtual bool IsTileLoaded(const FTileKey& Key) const = 0;
	};

	/**
	 * Errore geometrico di un livello, in metri.
	 *
	 * E' il passo fra post a quel livello: raffinando al livello successivo il
	 * campionamento si dimezza, quindi l'errore che si toglie e' di quell'ordine.
	 *
	 * E' un'APPROSSIMAZIONE, ed e' giusto saperlo. L'errore geometrico vero di
	 * una tile sarebbe lo scostamento verticale massimo fra la sua superficie e
	 * quella dei figli: su una pianura e' quasi zero anche a livello grossolano,
	 * su una cresta alpina e' molto piu' grande del passo. Calcolarlo e'
	 * compito della pipeline, e richiederebbe un campo in piu' nell'header della
	 * tile (per questo il formato ha un numero di versione). Finche' non c'e',
	 * il passo e' la stima conservativa ragionevole: sovrastima in pianura,
	 * cioe' raffina un po' piu' del necessario, che e' il verso giusto in cui
	 * sbagliare.
	 */
	double GeometricErrorMetres(uint32_t Level);

	/**
	 * Errore su schermo, in PIXEL.
	 *
	 *     sse = errore_geometrico * altezza_schermo / (distanza * 2 * tan(fov/2))
	 *
	 * E' la proiezione prospettica dell'errore geometrico. La distanza si misura
	 * dalla SUPERFICIE del volume di contenimento, non dal suo centro: usando il
	 * centro, una tile enorme che contiene la camera darebbe distanza grande e
	 * quindi errore piccolo, e non verrebbe mai raffinata proprio quando si ha
	 * il naso sopra.
	 */
	double ComputeScreenSpaceError(double GeometricError, double DistanceMetres,
	                               const FViewParameters& View);

	/**
	 * Sceglie le tile da disegnare e quelle da chiedere.
	 *
	 * L'attraversamento e' ITERATIVO con uno stack esplicito, non ricorsivo: a
	 * livello 14 la profondita' e' 15, che ricorsivamente starebbe anche in
	 * piedi, ma lo stack esplicito rende il costo prevedibile e permette di
	 * imporre un tetto ai nodi visitati senza artifici.
	 */
	void SelectTiles(const FViewParameters& View, const ITileAvailability& Availability,
	                 uint32_t MinLevel, uint32_t MaxLevel,
	                 FSelectionResult& OutResult,
	                 const Core::FEllipsoid& Ellipsoid = Core::WGS84,
	                 int32_t MaxNodesToVisit = 200000);

	/**
	 * La stessa scelta per PIU' VISTE insieme (i canali di un simulatore, uno
	 * specchietto, una vista attaccata a un'entita' lontana): una tile si
	 * scarta solo se NESSUNA vista la vede (frustum, orizzonte), e si
	 * raffina se UNA vista qualsiasi lo chiede. Per ogni tile decide la vista
	 * piu' esigente: quella con l'errore piu' grande rispetto alla sua soglia
	 * (che tiene conto del suo "fuori vista" e della sua isteresi). Con una
	 * vista sola e' esattamente SelectTiles.
	 */
	void SelectTilesMulti(const FViewParameters* Views, size_t ViewCount, const ITileAvailability& Availability,
	                 uint32_t MinLevel, uint32_t MaxLevel,
	                 FSelectionResult& OutResult,
	                 const Core::FEllipsoid& Ellipsoid = Core::WGS84,
	                 int32_t MaxNodesToVisit = 200000);

	// ======================================================================
	//  IMPLEMENTAZIONE
	//
	//  Lo strato puro e' HEADER-ONLY, e non per stile: in Unreal ogni modulo
	//  e' una DLL, e un simbolo definito in un .cpp non e' visibile agli altri
	//  moduli se non viene esportato con la macro API del modulo. Esportarlo
	//  significherebbe pero' mettere una macro del motore dentro lo strato che
	//  per definizione non deve sapere di stare dentro Unreal: proprio la
	//  perdita che la separazione in due strati esiste per evitare.
	//  Header-only risolve alla radice, e su funzioni matematiche di poche
	//  righe non costa niente.
	// ======================================================================

	namespace Tiles = GeoWorld::Tiles;

	inline double GeometricErrorMetres(uint32_t Level)
	{
		// Passo fra post in metri, approssimazione sferica: serve a dimensionare
		// un errore, non a posizionare nulla.
		constexpr double MetresPerDegreeLat = 111132.0;
		return Tiles::PostSpacingDeg(Level) * MetresPerDegreeLat;
	}

	inline double ComputeScreenSpaceError(double GeometricError, double DistanceMetres,
	                               const FViewParameters& View)
	{
		const double Distance = std::max(DistanceMetres, View.NearClipMetres);
		const double FrustumHeightAtDistance =
			2.0 * Distance * std::tan(View.VerticalFovRad * 0.5);

		if (FrustumHeightAtDistance <= 0.0)
		{
			return 0.0;
		}
		return GeometricError * View.ScreenHeightPixels / FrustumHeightAtDistance;
	}

	namespace Detail
	{
		/** Priorita' per il loader: piu' alta = piu' urgente. */
		inline int32_t PriorityFromError(double ScreenSpaceError, double MaxError)
		{
			// Una tile con errore dieci volte oltre la soglia e' molto piu'
			// urgente di una appena sopra: la scala e' logaritmica perche' gli
			// errori si distribuiscono su ordini di grandezza.
			if (ScreenSpaceError <= MaxError) { return 0; }
			const double Ratio = ScreenSpaceError / std::max(MaxError, 1e-6);
			return static_cast<int32_t>(std::min(6.0, 1.0 + std::log2(Ratio)));
		}
	}

	inline void SelectTiles(const FViewParameters& View, const ITileAvailability& Availability,
	                 uint32_t MinLevel, uint32_t MaxLevel,
	                 FSelectionResult& OutResult, const FEllipsoid& Ellipsoid,
	                 int32_t MaxNodesToVisit)
	{
		SelectTilesMulti(&View, 1, Availability, MinLevel, MaxLevel, OutResult, Ellipsoid, MaxNodesToVisit);
	}

	inline void SelectTilesMulti(const FViewParameters* Views, size_t ViewCount, const ITileAvailability& Availability,
	                 uint32_t MinLevel, uint32_t MaxLevel,
	                 FSelectionResult& OutResult, const FEllipsoid& Ellipsoid,
	                 int32_t MaxNodesToVisit)
	{
		OutResult.Reset();
		if (!Views || ViewCount == 0) { return; }

		// Per ogni vista il suo frustum e, se serve, un secondo piu' largo per
		// decidere cosa e' "fuori vista" (vedi OutOfViewMarginFactor).
		std::vector<FFrustumPlanes> Planes(ViewCount), WidePlanes(ViewCount);
		std::vector<char> ReduceOutOfView(ViewCount, 0);
		for (size_t V = 0; V < ViewCount; ++V)
		{
			const FViewParameters& View = Views[V];
			Planes[V] = MakeFrustumPlanes(View);
			ReduceOutOfView[V] = (!View.bFrustumCulling && View.OutOfViewErrorFactor > 1.0) ? 1 : 0;
			WidePlanes[V] = Planes[V];
			if (ReduceOutOfView[V])
			{
				FViewParameters Wide = View;
				Wide.FrustumMarginFactor = std::max(View.FrustumMarginFactor, View.OutOfViewMarginFactor);
				WidePlanes[V] = MakeFrustumPlanes(Wide);
			}
		}

		// Radici: tutte le tile del livello minimo. Al livello 0 sono due, e
		// scartarne una costa due test: non vale la pena di nessuna furbizia.
		std::vector<FTileKey> Stack;
		for (uint32_t Y = 0; Y < Tiles::TilesY(MinLevel); ++Y)
		{
			for (uint32_t X = 0; X < Tiles::TilesX(MinLevel); ++X)
			{
				Stack.push_back(FTileKey{ MinLevel, X, Y });
			}
		}

		while (!Stack.empty() && OutResult.NodesVisited < MaxNodesToVisit)
		{
			const FTileKey Key = Stack.back();
			Stack.pop_back();
			++OutResult.NodesVisited;

			// --- Esiste? ------------------------------------------------------
			// Prima domanda, e la piu' economica: viene dall'indice in memoria.
			// Un nodo che non esiste non ha nemmeno figli da considerare.
			double MinHeight = 0.0, MaxHeight = 0.0;
			if (!Availability.TileExists(Key) ||
			    !Availability.GetHeightRange(Key, MinHeight, MaxHeight))
			{
				++OutResult.CulledByMissing;
				continue;
			}

			const Tiles::FTileBounds Bounds = Tiles::GetTileBounds(Key.Level, Key.X, Key.Y);
			const FTileBoundingVolume Volume = MakeTileBoundingVolume(
				Bounds.West, Bounds.South, Bounds.East, Bounds.North,
				MinHeight, MaxHeight, Ellipsoid);

			// Ogni vista dice la sua; decide la piu' esigente.
			bool bAllFrustumCulled = true, bAllHorizonCulled = true;
			double BestRatio = -1.0, ScreenSpaceError = 0.0, DistanceToSurface = 0.0, Threshold = 0.0;
			for (size_t V = 0; V < ViewCount; ++V)
			{
				const FViewParameters& View = Views[V];

				// --- Fuori dalla vista? ---------------------------------------
				// Solo se richiesto: vedi FViewParameters::bFrustumCulling.
				if (View.bFrustumCulling && !IsSphereInFrustum(Planes[V], Volume.Centre, Volume.Radius)) { continue; }
				bAllFrustumCulled = false;

				// --- Dietro la curvatura? -------------------------------------
				// Questo test e' cio' che evita di considerare mezzo pianeta a
				// ogni frame: senza, tutte le tile dell'emisfero passerebbero il
				// frustum quando si guarda l'orizzonte.
				//
				// Si usa il test sul RETTANGOLO e non quello sulla sfera: la
				// sfera non riesce a scartare le tile grandi (vedi Culling.h).
				// Con il frustum acceso non si notava; senza, e' l'unico filtro
				// che tiene fuori l'altra faccia del pianeta.
				if (IsTileRectBeyondHorizon(Bounds.West, Bounds.South, Bounds.East, Bounds.North,
				                            MaxHeight, View.CameraEcef, Ellipsoid))
				{
					continue;
				}
				bAllHorizonCulled = false;

				// --- Quanto sbaglio se mi fermo qui? ---------------------------
				const double DistanceToCentre = (Volume.Centre - View.CameraEcef).Length();
				const double Distance = std::max(0.0, DistanceToCentre - Volume.Radius);
				const double Error = ComputeScreenSpaceError(
					GeometricErrorMetres(Key.Level) * View.GeometricErrorScale, Distance, View);

				// Fuori dalla vista si tollera di piu' (vedi OutOfViewErrorFactor).
				double ViewThreshold = View.MaxScreenSpaceError;
				if (ReduceOutOfView[V] && !IsSphereInFrustum(WidePlanes[V], Volume.Centre, Volume.Radius))
				{
					ViewThreshold *= View.OutOfViewErrorFactor;
				}

				// Isteresi: chi era raffinato resta raffinato un po' piu' a lungo.
				if (View.PreviouslyRefined && View.PreviouslyRefined->count(Key) > 0)
				{
					ViewThreshold *= View.RefineHysteresis;
				}

				const double Ratio = Error / std::max(ViewThreshold, 1e-12);
				if (Ratio > BestRatio)
				{
					BestRatio = Ratio;
					ScreenSpaceError = Error;
					DistanceToSurface = Distance;
					Threshold = ViewThreshold;
				}
			}
			if (bAllFrustumCulled)
			{
				++OutResult.CulledByFrustum;
				continue;
			}
			if (bAllHorizonCulled)
			{
				++OutResult.CulledByHorizon;
				continue;
			}

			const bool bAtMaxLevel = (Key.Level >= MaxLevel);
			const bool bErrorAcceptable = (ScreenSpaceError <= Threshold);

			if (bErrorAcceptable || bAtMaxLevel)
			{
				OutResult.WorstScreenSpaceError =
					std::max(OutResult.WorstScreenSpaceError, ScreenSpaceError);

				if (Availability.IsTileLoaded(Key))
				{
					OutResult.ToRender.push_back(FSelectedTile{ Key, ScreenSpaceError, DistanceToSurface });
				}
				else
				{
					OutResult.ToLoad.push_back(FTileRequest{
						Key, Detail::PriorityFromError(ScreenSpaceError, Threshold),
						ScreenSpaceError });
				}
				continue;
			}

			// --- Raffinare, ma solo se i figli ci sono gia' -------------------
			//
			// REGOLA CHE EVITA I BUCHI: non si scende finche' i figli non sono
			// caricati. Scendere subito significherebbe smettere di disegnare
			// questo nodo senza avere ancora niente da mettere al suo posto, e
			// il terreno sparirebbe per i frame necessari al caricamento.
			// Si chiedono i figli e INTANTO si continua a disegnare il padre:
			// sfocato, ma continuo.
			FTileKey Children[4];
			int32_t ExistingChildren = 0;
			int32_t LoadedChildren = 0;

			for (int32_t Index = 0; Index < 4; ++Index)
			{
				const FTileKey Child = Key.GetChild(Index);
				if (!Availability.TileExists(Child)) { continue; }

				Children[ExistingChildren++] = Child;
				if (Availability.IsTileLoaded(Child)) { ++LoadedChildren; }
			}

			if (ExistingChildren > 0 && LoadedChildren == ExistingChildren)
			{
				++OutResult.RefinedNodes;
				OutResult.Refined.push_back(Key);
				for (int32_t Index = 0; Index < ExistingChildren; ++Index)
				{
					Stack.push_back(Children[Index]);
				}
				continue;
			}

			// Figli non ancora pronti: chiedili e tieni il padre a schermo.
			const int32_t Priority = Detail::PriorityFromError(ScreenSpaceError, Threshold);
			for (int32_t Index = 0; Index < ExistingChildren; ++Index)
			{
				if (!Availability.IsTileLoaded(Children[Index]))
				{
					OutResult.ToLoad.push_back(FTileRequest{
						Children[Index], Priority, ScreenSpaceError });
				}
			}

			OutResult.WorstScreenSpaceError =
				std::max(OutResult.WorstScreenSpaceError, ScreenSpaceError);

			if (Availability.IsTileLoaded(Key))
			{
				OutResult.ToRender.push_back(FSelectedTile{ Key, ScreenSpaceError, DistanceToSurface });
			}
			else
			{
				OutResult.ToLoad.push_back(FTileRequest{ Key, Priority + 1, ScreenSpaceError });
			}
		}

		// Le richieste piu' urgenti per prime: il loader ha una coda a priorita'
		// ma ordinare qui rende deterministico anche l'ordine di inserimento.
		std::stable_sort(OutResult.ToLoad.begin(), OutResult.ToLoad.end(),
			[](const FTileRequest& A, const FTileRequest& B)
			{
				return A.Priority > B.Priority;
			});
	}

}
