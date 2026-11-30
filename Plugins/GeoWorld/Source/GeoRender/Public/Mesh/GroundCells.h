// =============================================================================
//  GroundCells.h -- Celle attorno alla camera, a bande, sul terreno DISEGNATO.
//  STRATO: C++ PURO, header-only.
//
//  Quello che serve a chiunque metta oggetti sul terreno a celle attorno
//  alla camera: gli alberi (Vegetation/VegetationCells.h) e gli edifici
//  (Buildings/BuildingCells.h). Provato dai test di tutti e due.
//
//   - QUALI CELLE: quelle con un punto entro il raggio IN ORIZZONTALE (anche
//     in volo il cerchio resta largo: si toglie tutto solo sopra una quota),
//     piu' quelle verso cui si sta andando; prima quelle davanti
//     (CellsAround, FViewer, FCameraMotion);
//   - LE BANDE: vicino, medio, lontano, fuori, con l'ISTERESI (BandFor): per
//     cambiare banda si supera il confine di qualche decina di metri, o una
//     cella sul confine cambierebbe a ogni passo della camera;
//   - IL SUOLO: la quota e la pendenza del terreno DISEGNATO, dalle tile di
//     terreno visibili (FGroundSurfaces), e la FIRMA di quelle tile
//     (SurfaceSignature): quando il terreno sotto si affina la firma cambia,
//     e la cella si rifa' sul terreno nuovo.
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "Geo/Ellipsoid.h"
#include "Mesh/TileMesh.h"
#include "Tiles/TileKey.h"
#include "Tiles/TilingScheme.h"

namespace GeoWorld::Cells
{
	// =========================================================================
	//  Dal punto geografico al frame locale della cella
	// =========================================================================

	/**
	 * Il frame di una cella: origine al suo centro sull'ellissoide, assi NEU
	 * (nord, est, alto: gli stessi delle tile del terreno, vedi TileMesh.h).
	 * Le istanze degli alberi e i vertici degli edifici stanno qui, in metri; la trasformazione del
	 * componente porta il frame nel mondo (e il rebase cambia solo quella).
	 */
	struct FCellFrame
	{
		Core::FGeodetic Origin;
		Core::FEcef OriginEcef;
		Core::FMat3 EcefToLocal;

		static FCellFrame At(double LatDeg, double LonDeg)
		{
			FCellFrame Frame;
			Frame.Origin = Core::FGeodetic::FromDegrees(LatDeg, LonDeg, 0.0);
			Frame.OriginEcef = Core::GeodeticToEcef(Frame.Origin, Core::WGS84);
			Frame.EcefToLocal = Core::MakeNeuBasis(Frame.Origin.LatRad, Frame.Origin.LonRad);
			return Frame;
		}

		/** Il punto (gradi, quota ellissoidica) in metri nel frame: nord, est, alto. */
		void Local(double LatDeg, double LonDeg, double HeightM, double Out[3]) const
		{
			const Core::FEcef Point = Core::GeodeticToEcef(Core::FGeodetic::FromDegrees(LatDeg, LonDeg, HeightM), Core::WGS84);
			const Core::FEcef Local = EcefToLocal.Transform(Point - OriginEcef);
			Out[0] = Local.X;
			Out[1] = Local.Y;
			Out[2] = Local.Z;
		}
	};

	/** Le bande, dalla camera: 0 vicino, 1 medio, 2 lontano, 3 fuori. */
	inline constexpr int32_t BandOutside = 3;

	struct FBandSettings
	{
		// I default sono quelli degli alberi; gli edifici hanno i loro.
		/** Fin qui la banda vicina (tutto, con l'ombra). */
		double NearM = 700.0;
		/** Fin qui la banda media. */
		double MidM = 1500.0;
		/** Fin qui la banda lontana; oltre niente: c'e' la foto. */
		double FarM = 2500.0;
		/** Per cambiare banda si supera il confine di tanto. */
		double HysteresisM = 75.0;
		/**
		 * Sopra questa quota dal suolo, niente (in multipli di FarM). Sotto, il
		 * cerchio e' sempre largo FarM in orizzontale: in volo si vede lontano.
		 */
		double MaxAboveGroundFactor = 1.0;

		double MaxAboveGroundM() const { return FarM * MaxAboveGroundFactor; }

		/** Cambia il raggio tenendo le proporzioni fra le bande (geo.Vegetation.Radius). */
		void SetFarM(double InFarM)
		{
			const double Far = std::max(200.0, InFarM);
			NearM = Far * 0.28;
			MidM = Far * 0.60;
			FarM = Far;
		}
	};

	namespace CellDetail
	{
		inline constexpr double MetresPerDegreeLat = 111132.0;
		inline constexpr double MetresPerDegreeLonAtEquator = 111320.0;
		inline constexpr double DegToRad = 3.14159265358979323846 / 180.0;

		inline double MetresPerDegreeLon(double LatDeg)
		{
			return MetresPerDegreeLonAtEquator * std::max(0.01, std::cos(LatDeg * DegToRad));
		}
	}

	/**
	 * La distanza dalla camera al punto della cella piu' vicino, m: in
	 * orizzontale (zero se la camera e' sopra la cella) e in verticale
	 * l'altezza della camera sopra il suolo.
	 */
	inline double DistanceToCellM(double CameraLatDeg, double CameraLonDeg, double AboveGroundM,
	                              const Tiles::FTileBounds& Cell)
	{
		using namespace CellDetail;
		const double Lat = std::clamp(CameraLatDeg, Cell.South, Cell.North);
		const double Lon = std::clamp(CameraLonDeg, Cell.West, Cell.East);
		const double North = (Lat - CameraLatDeg) * MetresPerDegreeLat;
		const double East = (Lon - CameraLonDeg) * MetresPerDegreeLon(CameraLatDeg);
		const double Up = std::max(0.0, AboveGroundM);
		return std::sqrt(North * North + East * East + Up * Up);
	}

	/**
	 * La banda di una cella a questa distanza. Previous e' quella che ha
	 * adesso (0..3), o -1 se e' nuova: una cella nuova prende la sua banda
	 * senza isteresi.
	 */
	inline int32_t BandFor(double DistanceM, const FBandSettings& Settings, int32_t Previous)
	{
		const double Limits[3] = { Settings.NearM, Settings.MidM, Settings.FarM };
		int32_t Band = BandOutside;
		for (int32_t Index = 0; Index < 3; ++Index)
		{
			if (DistanceM <= Limits[Index]) { Band = Index; break; }
		}
		if (Previous < 0 || Previous > BandOutside || Band == Previous) { return Band; }
		// Allontanandosi si lascia la banda solo HysteresisM oltre il suo confine;
		// avvicinandosi si entra solo HysteresisM dentro il confine di quella nuova.
		if (Band > Previous && DistanceM <= Limits[Previous] + Settings.HysteresisM) { return Previous; }
		if (Band < Previous && DistanceM > Limits[Previous - 1] - Settings.HysteresisM) { return Previous; }
		return Band;
	}

	// =========================================================================
	//  In volo: dove si va, e che cosa caricare prima
	// =========================================================================

	/**
	 * La velocita' della camera, stimata dalle posizioni (una ogni giro di
	 * celle, ~4 al secondo). Smussata (un quarto di secondo di scatto non deve
	 * girare tutto il caricamento), e azzerata da un salto (un teletrasporto,
	 * geo.Database.Open che porta la camera altrove) o da una pausa lunga.
	 */
	class FCameraMotion
	{
	public:
		/** Smussatura, s: la velocita' segue quella vera con questo ritardo. */
		static constexpr double SmoothingS = 0.75;
		/** Oltre questa velocita' e' un salto, non un volo (Mach 9). */
		static constexpr double MaxPlausibleMps = 3000.0;
		/** Una pausa piu' lunga di cosi' (il gioco fermo): si riparte da zero. */
		static constexpr double MaxGapS = 2.0;

		void Add(double LatDeg, double LonDeg, double TimeS)
		{
			using namespace CellDetail;
			if (bHave)
			{
				const double Dt = TimeS - LastTimeS;
				if (Dt <= 1e-3) { return; }
				const double North = (LatDeg - LastLatDeg) * MetresPerDegreeLat / Dt;
				const double East = (LonDeg - LastLonDeg) * MetresPerDegreeLon(LatDeg) / Dt;
				if (Dt > MaxGapS || std::sqrt(North * North + East * East) > MaxPlausibleMps)
				{
					NorthMps = 0.0;
					EastMps = 0.0;
				}
				else
				{
					const double Blend = 1.0 - std::exp(-Dt / SmoothingS);
					NorthMps += (North - NorthMps) * Blend;
					EastMps += (East - EastMps) * Blend;
				}
			}
			LastLatDeg = LatDeg;
			LastLonDeg = LonDeg;
			LastTimeS = TimeS;
			bHave = true;
		}

		void Reset() { *this = FCameraMotion(); }
		double SpeedMps() const { return std::sqrt(NorthMps * NorthMps + EastMps * EastMps); }

		double NorthMps = 0.0, EastMps = 0.0;

	private:
		double LastLatDeg = 0.0, LastLonDeg = 0.0, LastTimeS = 0.0;
		bool bHave = false;
	};

	/** Chi guarda: dove, quanto sopra il suolo, e come si muove (in orizzontale). */
	struct FViewer
	{
		double LatDeg = 0.0, LonDeg = 0.0;
		double AboveGroundM = 0.0;
		/** m/s verso nord e verso est (FCameraMotion). */
		double NorthMps = 0.0, EastMps = 0.0;

		static FViewer At(double InLatDeg, double InLonDeg, double InAboveGroundM)
		{
			FViewer Viewer;
			Viewer.LatDeg = InLatDeg;
			Viewer.LonDeg = InLonDeg;
			Viewer.AboveGroundM = InAboveGroundM;
			return Viewer;
		}

		FViewer& Moving(const FCameraMotion& Motion)
		{
			NorthMps = Motion.NorthMps;
			EastMps = Motion.EastMps;
			return *this;
		}
	};

	/**
	 * Quanto si guarda avanti. A 250 m/s (un aereo veloce) in 4 s si fa un
	 * chilometro: le celle la' devono essere pronte prima di entrare nel
	 * cerchio, e quelle davanti contano piu' di quelle dietro (che si lasciano).
	 */
	struct FLookAhead
	{
		/** Il cerchio si allunga verso dove si va: tanti secondi di volo... */
		double Seconds = 4.0;
		/** ...ma non oltre questa frazione del raggio. */
		double MaxFraction = 0.5;
		/** La precedenza a chi sta davanti: a questa velocita' e' a meta' del massimo. */
		double HalfBiasSpeedMps = 60.0;
		/** Il massimo: una cella davanti di D metri conta come se fosse a D * (1 - MaxBias). */
		double MaxBias = 0.7;
	};

	struct FCellRef
	{
		Tiles::FTileKey Key;
		/** Dalla camera al punto piu' vicino della cella, contando la quota: decide la BANDA (il dettaglio). */
		double DistanceM = 0.0;
		/** In orizzontale, dalla camera o dal punto dove sara' (il piu' vicino dei due): decide se la cella C'E'. */
		double CoverageM = 0.0;
		/** L'ordine in cui si fanno le celle: le piu' vicine, e quelle davanti prima di quelle dietro. */
		double PriorityM = 0.0;
	};

	/** In orizzontale, dal punto al punto piu' vicino della cella, m. */
	inline double HorizontalToCellM(double LatDeg, double LonDeg, const Tiles::FTileBounds& Cell)
	{
		return DistanceToCellM(LatDeg, LonDeg, 0.0, Cell);
	}

	/**
	 * Le celle (del livello Level) da avere attorno a chi guarda:
	 *  - quelle entro RadiusM IN ORIZZONTALE dalla camera, o dal punto dove la
	 *    camera sara' fra Ahead.Seconds (al massimo Ahead.MaxFraction * RadiusM
	 *    avanti): in volo il cerchio non si stringe, e davanti si allunga;
	 *  - nessuna se la camera e' piu' alta di MaxAboveGroundM sopra il suolo.
	 * In ordine di precedenza (PriorityM): la distanza vera, meno uno sconto per
	 * chi sta davanti, che cresce con la velocita'.
	 */
	inline void CellsAround(const FViewer& Viewer, double RadiusM, double MaxAboveGroundM, uint32_t Level,
	                        std::vector<FCellRef>& Out, const FLookAhead& Ahead = FLookAhead())
	{
		using namespace CellDetail;
		Out.clear();
		if (RadiusM <= 0.0 || Viewer.AboveGroundM > MaxAboveGroundM) { return; }
		const double MetresLon = MetresPerDegreeLon(Viewer.LatDeg);
		const double Speed = std::sqrt(Viewer.NorthMps * Viewer.NorthMps + Viewer.EastMps * Viewer.EastMps);
		double DirNorth = 0.0, DirEast = 0.0, AheadM = 0.0;
		if (Speed > 1.0)
		{
			DirNorth = Viewer.NorthMps / Speed;
			DirEast = Viewer.EastMps / Speed;
			AheadM = std::min(Speed * Ahead.Seconds, Ahead.MaxFraction * RadiusM);
		}
		const double Bias = Ahead.MaxBias * Speed / (Speed + std::max(1.0, Ahead.HalfBiasSpeedMps));
		const double AheadLat = std::clamp(Viewer.LatDeg + DirNorth * AheadM / MetresPerDegreeLat, -90.0, 90.0);
		const double AheadLon = Viewer.LonDeg + DirEast * AheadM / MetresLon;

		// Il rettangolo che contiene i due cerchi.
		const double DeltaLat = RadiusM / MetresPerDegreeLat;
		const double DeltaLon = RadiusM / MetresLon;
		uint32_t X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
		Tiles::TileForLonLat(Level, std::min(Viewer.LonDeg, AheadLon) - DeltaLon,
			std::min(90.0, std::max(Viewer.LatDeg, AheadLat) + DeltaLat), X0, Y0);
		Tiles::TileForLonLat(Level, std::max(Viewer.LonDeg, AheadLon) + DeltaLon,
			std::max(-90.0, std::min(Viewer.LatDeg, AheadLat) - DeltaLat), X1, Y1);
		const double Up = std::max(0.0, Viewer.AboveGroundM);
		for (uint32_t Y = Y0; Y <= Y1; ++Y)
		{
			for (uint32_t X = X0; X <= X1; ++X)
			{
				const Tiles::FTileBounds Bounds = Tiles::GetTileBounds(Level, X, Y);
				const double FromCamera = HorizontalToCellM(Viewer.LatDeg, Viewer.LonDeg, Bounds);
				const double FromAhead = AheadM > 0.0 ? HorizontalToCellM(AheadLat, AheadLon, Bounds) : FromCamera;
				const double Coverage = std::min(FromCamera, FromAhead);
				if (Coverage > RadiusM) { continue; }
				FCellRef Ref;
				Ref.Key = Tiles::FTileKey{ Level, X, Y };
				Ref.DistanceM = std::sqrt(FromCamera * FromCamera + Up * Up);
				Ref.CoverageM = Coverage;
				// Davanti: la proiezione del centro della cella sulla direzione del moto.
				const double North = (Bounds.CentreLat() - Viewer.LatDeg) * MetresPerDegreeLat;
				const double East = (Bounds.CentreLon() - Viewer.LonDeg) * MetresLon;
				const double Along = North * DirNorth + East * DirEast;
				Ref.PriorityM = Ref.DistanceM - Bias * std::max(0.0, std::min(Along, FromCamera));
				Out.push_back(Ref);
			}
		}
		std::sort(Out.begin(), Out.end(), [](const FCellRef& A, const FCellRef& B)
		{
			return A.PriorityM != B.PriorityM ? A.PriorityM < B.PriorityM : A.Key.Pack() < B.Key.Pack();
		});
	}

	/**
	 * La banda di una cella di CellsAround. Il dettaglio dalla distanza vera
	 * (con la quota: da 3 km di quota niente banda vicina); ma una cella
	 * coperta (entro FarM in orizzontale, o davanti) e' almeno nella banda
	 * lontana, a qualunque quota sotto il tetto. Per uscire si supera FarM di
	 * HysteresisM, come per le bande.
	 */
	inline int32_t BandForCell(const FCellRef& Ref, const FBandSettings& Settings, int32_t Previous)
	{
		const bool bShown = Previous >= 0 && Previous < BandOutside;
		if (Ref.CoverageM > Settings.FarM + (bShown ? Settings.HysteresisM : 0.0)) { return BandOutside; }
		return std::min<int32_t>(BandFor(Ref.DistanceM, Settings, Previous), BandOutside - 1);
	}

	/**
	 * Che lavoro serve a una cella: l'ordine in cui si lanciano. Prima riempire
	 * i buchi (una cella che non ha ancora niente a schermo), poi il dettaglio
	 * (una banda nuova), per ultimo il terreno affinato sotto (la cella c'e',
	 * solo un po' piu' alta o piu' bassa). Senza quest'ordine, volando, il
	 * terreno che si affina attorno alla camera rifarebbe le celle vicine prima
	 * che si riempiano quelle davanti.
	 */
	enum class ECellWork : int32_t { FillHole = 0, NewBand = 1, NewGround = 2 };

	struct FCellJob
	{
		uint64_t Packed = 0;
		ECellWork Work = ECellWork::FillHole;
		double PriorityM = 0.0;
	};

	inline void SortJobs(std::vector<FCellJob>& Jobs)
	{
		std::stable_sort(Jobs.begin(), Jobs.end(), [](const FCellJob& A, const FCellJob& B)
		{
			if (A.Work != B.Work) { return static_cast<int32_t>(A.Work) < static_cast<int32_t>(B.Work); }
			return A.PriorityM < B.PriorityM;
		});
	}

	/**
	 * La firma del terreno sotto una cella: le tile visibili che la toccano e
	 * il passo della mesh. 0 = nessun terreno (la cella aspetta).
	 */
	inline uint64_t SurfaceSignature(std::vector<Tiles::FTileKey> Keys, int32_t Step)
	{
		if (Keys.empty()) { return 0; }
		std::sort(Keys.begin(), Keys.end(),
			[](const Tiles::FTileKey& A, const Tiles::FTileKey& B) { return A.Pack() < B.Pack(); });
		uint64_t Hash = 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(Step);
		for (const Tiles::FTileKey& Key : Keys)
		{
			Hash ^= Key.Pack() + 0x9E3779B97F4A7C15ull + (Hash << 6) + (Hash >> 2);
		}
		return Hash == 0 ? 1 : Hash;
	}

	/**
	 * I due rettangoli hanno un pezzo di area in comune? Un bordo condiviso
	 * non basta: la tile di terreno accanto non porta alberi alla cella, e
	 * metterla nella firma rifarebbe la cella quando cambia la vicina.
	 */
	inline bool BoundsOverlap(const Tiles::FTileBounds& A, const Tiles::FTileBounds& B)
	{
		return A.West < B.East && B.West < A.East && A.South < B.North && B.South < A.North;
	}

	/**
	 * Il terreno DISEGNATO sotto una cella: le tile visibili che la toccano,
	 * ognuna con il suo FSurfaceSampler (stessa griglia e stessa diagonale della
	 * mesh). Tiene vive le quote (shared_ptr): il worker le legge mentre il
	 * game thread va avanti.
	 */
	class FGroundSurfaces
	{
	public:
		void Add(std::shared_ptr<const Tiles::FHeightTile> Tile, int32_t Step)
		{
			if (!Tile || !Tile->IsValid()) { return; }
			const Tiles::FHeightTile& Heights = *Tile;
			Pieces.push_back(FPiece{ std::move(Tile), Mesh::FSurfaceSampler(Heights, Step),
				Tiles::GetTileBounds(Heights.Key.Level, Heights.Key.X, Heights.Key.Y), Heights.Key.Level });
		}

		bool IsEmpty() const { return Pieces.empty(); }
		size_t Count() const { return Pieces.size(); }

		/**
		 * Quota ellissoidica (m) e pendenza (gradi) del terreno disegnato nel
		 * punto. Falso se nessuna tile lo copre. Se due tile lo coprono (un
		 * bordo), vale la piu' fine.
		 */
		bool GroundAt(double LatDeg, double LonDeg, double& OutHeightM, double& OutSlopeDeg) const
		{
			using namespace CellDetail;
			const FPiece* Best = nullptr;
			for (const FPiece& Piece : Pieces)
			{
				if (LonDeg < Piece.Bounds.West || LonDeg > Piece.Bounds.East
					|| LatDeg < Piece.Bounds.South || LatDeg > Piece.Bounds.North) { continue; }
				if (!Best || Piece.Level > Best->Level) { Best = &Piece; }
			}
			if (!Best) { return false; }
			const Mesh::FSurfaceSampler& Surface = Best->Sampler;
			OutHeightM = Surface.HeightAt(LonDeg, LatDeg);

			// La pendenza: differenze di qua e di la' del punto, ProbeM metri.
			// Sul terreno disegnato (triangoli piani) e' la pendenza del
			// triangolo, o la media dei due vicini su uno spigolo.
			constexpr double ProbeM = 2.0;
			const double DeltaLat = ProbeM / MetresPerDegreeLat;
			const double DeltaLon = ProbeM / MetresPerDegreeLon(LatDeg);
			const double North = (Surface.HeightAt(LonDeg, LatDeg + DeltaLat) - Surface.HeightAt(LonDeg, LatDeg - DeltaLat)) / (2.0 * ProbeM);
			const double East = (Surface.HeightAt(LonDeg + DeltaLon, LatDeg) - Surface.HeightAt(LonDeg - DeltaLon, LatDeg)) / (2.0 * ProbeM);
			OutSlopeDeg = std::atan(std::sqrt(North * North + East * East)) / DegToRad;
			return true;
		}

	private:
		struct FPiece
		{
			std::shared_ptr<const Tiles::FHeightTile> Tile;
			Mesh::FSurfaceSampler Sampler;
			Tiles::FTileBounds Bounds;
			uint32_t Level = 0;
		};
		std::vector<FPiece> Pieces;
	};

}
