// =============================================================================
//  Test dello strato puro delle viste multiple, senza Unreal: le proiezioni
//  fuori asse, i canali, gli assi girati e la selezione delle tile che vede
//  tutte le viste insieme (SelectTilesMulti).
// =============================================================================
#include "Quadtree/TileSelector.h"
#include "Tiles/TilingScheme.h"
#include "Views/ViewChannels.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>

using namespace GeoWorld;
using namespace GeoWorld::Quadtree;
using namespace GeoWorld::Views;
using GeoWorld::Core::FGeodetic;
using GeoWorld::Tiles::FTileKey;

static int GPassed = 0, GFailed = 0;

static void Check(bool bCondition, const std::string& What, const std::string& Detail = {})
{
	(bCondition ? GPassed : GFailed)++;
	std::printf("  [%s] %s%s%s\n", bCondition ? " ok " : "FAIL", What.c_str(),
		Detail.empty() ? "" : "  -> ", Detail.c_str());
}

static void Section(const char* Title) { std::printf("\n== %s ==\n", Title); }

static std::string Fmt(const char* Format, double Value)
{
	char Buffer[160];
	std::snprintf(Buffer, sizeof(Buffer), Format, Value);
	return Buffer;
}

static bool Near(double A, double B, double Tolerance) { return std::fabs(A - B) <= Tolerance; }

static bool NearVector(const FEcef& A, const FEcef& B, double Tolerance) { return (A - B).Length() <= Tolerance; }

static FEcef CrossOf(const FEcef& A, const FEcef& B)
{
	return FEcef{ A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X };
}

// ===========================================================================
static void TestProjection()
{
	Section("1. La proiezione: simmetrica e fuori asse");

	// Simmetrica: e' la matrice di Unreal (FReversedZPerspectiveMatrix), M00 = 1 / tan(meta' campo).
	const FFrustumAngles Sym = SymmetricFrustum(90.0, 16.0 / 9.0);
	const double TopExpected = std::atan(1.0 / (16.0 / 9.0)) * Core::RadToDeg;
	Check(Near(Sym.Right, 45.0, 1e-12) && Near(Sym.Left, -45.0, 1e-12), "90 gradi: da -45 a +45");
	Check(Near(Sym.Top, TopExpected, 1e-9) && Near(Sym.Bottom, -TopExpected, 1e-9), "16:9: l'alto e il basso dalle proporzioni",
		Fmt("%.4f gradi", Sym.Top));
	Check(Sym.IsSymmetric(), "si riconosce simmetrico");

	const FMatrix4 P = OffAxisProjection(Sym, 10.0);
	Check(Near(P.M[0][0], 1.0, 1e-12) && Near(P.M[1][1], 16.0 / 9.0, 1e-12), "M00 = 1, M11 = 16/9 (come la matrice di Unreal)");
	Check(P.M[2][0] == 0.0 && P.M[2][1] == 0.0, "simmetrica: nessuno spostamento del centro");

	double X = 0.0, Y = 0.0, Depth = 0.0;
	Project(P, 1.0 * 100.0, 0.0, 100.0, X, Y, Depth);
	Check(Near(X, 1.0, 1e-12) && Near(Y, 0.0, 1e-12), "il bordo destro (45 gradi) va a x = +1");
	Project(P, 0.0, std::tan(TopExpected * Core::DegToRad) * 50.0, 50.0, X, Y, Depth);
	Check(Near(Y, 1.0, 1e-12), "il bordo alto va a y = +1");
	Project(P, 0.0, 0.0, 10.0, X, Y, Depth);
	const double DepthAtNear = Depth;
	Project(P, 0.0, 0.0, 1.0e7, X, Y, Depth);
	Check(Near(DepthAtNear, 1.0, 1e-12) && Depth < 1e-5 && Depth > 0.0, "Z invertita: 1 al piano vicino, verso 0 lontano",
		Fmt("%.2e lontano", Depth));

	// Fuori asse: un canale che vede 10 gradi a sinistra e 50 a destra, 5 in basso e 25 in alto.
	FFrustumAngles Off;
	Off.Left = -10.0;
	Off.Right = 50.0;
	Off.Bottom = -5.0;
	Off.Top = 25.0;
	Check(!Off.IsSymmetric() && Near(Off.HorizontalFov(), 60.0, 1e-12) && Near(Off.VerticalFov(), 30.0, 1e-12),
		"fuori asse: 60 x 30 gradi, non simmetrico");
	const FMatrix4 Q = OffAxisProjection(Off, 10.0);
	const double TL = std::tan(-10.0 * Core::DegToRad), TR = std::tan(50.0 * Core::DegToRad);
	const double TB = std::tan(-5.0 * Core::DegToRad), TT = std::tan(25.0 * Core::DegToRad);
	double XL = 0.0, XR = 0.0, YB = 0.0, YT = 0.0, Ignored = 0.0, XC = 0.0, YC = 0.0;
	Project(Q, TL * 200.0, TB * 200.0, 200.0, XL, YB, Ignored);
	Project(Q, TR * 300.0, TT * 300.0, 300.0, XR, YT, Ignored);
	Check(Near(XL, -1.0, 1e-12) && Near(XR, 1.0, 1e-12), "il bordo a -10 va a -1, quello a +50 a +1");
	Check(Near(YB, -1.0, 1e-12) && Near(YT, 1.0, 1e-12), "il bordo a -5 va a -1, quello a +25 a +1");
	Project(Q, 0.5 * (TL + TR) * 70.0, 0.5 * (TB + TT) * 70.0, 70.0, XC, YC, Ignored);
	Check(Near(XC, 0.0, 1e-12) && Near(YC, 0.0, 1e-12), "il centro dello schermo e' a meta' delle tangenti");
	Project(Q, 0.0, 0.0, 100.0, XC, YC, Ignored);
	Check(XC < -0.5 && YC < -0.5, "l'asse della vista sta in basso a sinistra dello schermo",
		Fmt("x %.3f", XC) + Fmt(", y %.3f", YC));
	Project(Q, 0.0, 0.0, 10.0, XC, YC, Depth);
	Check(Near(Depth, 1.0, 1e-12), "anche fuori asse la profondita' al piano vicino e' 1");
}

// ===========================================================================
static void TestChannels()
{
	Section("2. I canali affiancati e lo specchietto");

	const std::vector<FChannel> Three = SideBySide(3, 180.0, 40.0, 1920, 1080);
	Check(Three.size() == 3, "tre canali");
	Check(Near(Three[0].Yaw, -60.0, 1e-12) && Near(Three[1].Yaw, 0.0, 1e-12) && Near(Three[2].Yaw, 60.0, 1e-12),
		"girati a -60, 0, +60");
	bool bContiguous = true;
	for (size_t I = 0; I + 1 < Three.size(); ++I)
	{
		if (!Near(Three[I].Yaw + Three[I].Frustum.Right, Three[I + 1].Yaw + Three[I + 1].Frustum.Left, 1e-12)) { bContiguous = false; }
	}
	Check(bContiguous, "i bordi combaciano (il destro di uno e' il sinistro del prossimo)");
	Check(Near(Three[0].Yaw + Three[0].Frustum.Left, -90.0, 1e-12) && Near(Three[2].Yaw + Three[2].Frustum.Right, 90.0, 1e-12),
		"coprono da -90 a +90");
	Check(Near(Three[1].Frustum.Top, 20.0, 1e-12) && Three[1].Frustum.IsSymmetric() && Three[2].Width == 1920,
		"ognuno 60 x 40, simmetrico, con i suoi pixel");

	const std::vector<FChannel> Five = SideBySide(5, 225.0, 45.0, 1280, 1024);
	Check(Near(Five[4].Yaw, 90.0, 1e-12) && Near(Five[0].Frustum.HorizontalFov(), 45.0, 1e-12), "cinque da 45: l'ultimo a +90");
	Check(SideBySide(0, 60.0, 40.0, 100, 100).size() == 1, "zero canali diventa uno");

	const FChannel Mirror = RearMirror(40.0, 800, 200);
	Check(Mirror.bMirror && Near(Mirror.Yaw, 180.0, 1e-12) && Near(Mirror.Frustum.HorizontalFov(), 40.0, 1e-12),
		"lo specchietto: dietro, 40 gradi, girato");
	Check(Near(std::tan(Mirror.Frustum.Right * Core::DegToRad) / std::tan(Mirror.Frustum.Top * Core::DegToRad), 4.0, 1e-9),
		"le proporzioni dello specchietto sono quelle dei pixel (4:1)");
}

// ===========================================================================
//  Gli assi girati, confrontati con la matrice di FRotator di Unreal (scritta
//  qui per conto suo: X avanti, Y destra, Z alto).
// ===========================================================================
static void UnrealAxes(double YawDeg, double PitchDeg, double RollDeg, FEcef& OutX, FEcef& OutY, FEcef& OutZ)
{
	const double SY = std::sin(YawDeg * Core::DegToRad), CY = std::cos(YawDeg * Core::DegToRad);
	const double SP = std::sin(PitchDeg * Core::DegToRad), CP = std::cos(PitchDeg * Core::DegToRad);
	const double SR = std::sin(RollDeg * Core::DegToRad), CR = std::cos(RollDeg * Core::DegToRad);
	OutX = FEcef{ CP * CY, CP * SY, SP };
	OutY = FEcef{ SR * SP * CY - CR * SY, SR * SP * SY + CR * CY, -SR * CP };
	OutZ = FEcef{ -(CR * SP * CY + SR * SY), CY * SR - CR * SP * SY, CR * CP };
}

static FEcef InBasis(const FEcef& V, const FEcef& F, const FEcef& R, const FEcef& U)
{
	return FEcef{ V.Dot(F), V.Dot(R), V.Dot(U) };
}

static void TestBasis()
{
	Section("3. Gli assi girati di un canale");

	// Un occhio qualsiasi (non allineato agli assi ECEF).
	const FEcef F0 = FEcef{ 1.0, 2.0, 0.5 }.Normalized();
	const FEcef R0 = CrossOf(F0, FEcef{ 0.0, 0.0, 1.0 }).Normalized();
	const FEcef U0 = CrossOf(R0, F0).Normalized();
	const double Handedness = CrossOf(F0, R0).Dot(U0);

	FEcef F, R, U;
	RotateBasis(F0, R0, U0, 90.0, 0.0, 0.0, F, R, U);
	Check(NearVector(F, R0, 1e-12) && NearVector(R, F0 * -1.0, 1e-12) && NearVector(U, U0, 1e-12),
		"imbardata +90: si guarda a destra, la destra e' dietro");
	RotateBasis(F0, R0, U0, 0.0, 90.0, 0.0, F, R, U);
	Check(NearVector(F, U0, 1e-12) && NearVector(U, F0 * -1.0, 1e-12), "beccheggio +90: si guarda in alto");
	RotateBasis(F0, R0, U0, 0.0, 0.0, 90.0, F, R, U);
	Check(NearVector(R, U0 * -1.0, 1e-12) && NearVector(U, R0, 1e-12) && NearVector(F, F0, 1e-12),
		"rollio +90: l'ala destra va giu', la testa a destra");

	// Angoli qualsiasi contro la matrice di Unreal, e la base resta ortonormale e della stessa mano.
	double WorstAxis = 0.0, WorstOrtho = 0.0;
	bool bSameHand = true;
	unsigned Seed = 12345u;
	auto Next = [&Seed]() { Seed = Seed * 1103515245u + 12345u; return ((Seed >> 8) & 0xFFFF) / 65535.0; };
	for (int I = 0; I < 300; ++I)
	{
		const double Yaw = -180.0 + 360.0 * Next(), Pitch = -89.0 + 178.0 * Next(), Roll = -180.0 + 360.0 * Next();
		RotateBasis(F0, R0, U0, Yaw, Pitch, Roll, F, R, U);
		FEcef X, Y, Z;
		UnrealAxes(Yaw, Pitch, Roll, X, Y, Z);
		WorstAxis = std::max({ WorstAxis, (InBasis(F, F0, R0, U0) - X).Length(), (InBasis(R, F0, R0, U0) - Y).Length(),
			(InBasis(U, F0, R0, U0) - Z).Length() });
		WorstOrtho = std::max({ WorstOrtho, std::fabs(F.Dot(R)), std::fabs(F.Dot(U)), std::fabs(R.Dot(U)), std::fabs(F.Length() - 1.0),
			std::fabs(R.Length() - 1.0), std::fabs(U.Length() - 1.0) });
		if (CrossOf(F, R).Dot(U) * Handedness < 0.0) { bSameHand = false; }
	}
	Check(WorstAxis < 1e-12, "300 rotazioni a caso: gli assi sono quelli di FRotator (imbardata, beccheggio, rollio)",
		Fmt("scarto %.1e", WorstAxis));
	Check(WorstOrtho < 1e-12 && bSameHand, "la base resta ortonormale e della stessa mano", Fmt("%.1e", WorstOrtho));
}

// ===========================================================================
static FViewParameters MakeHorizontalEye(double LatDeg, double LonDeg, double AltitudeM)
{
	FViewParameters View;
	View.CameraEcef = Core::GeodeticToEcef(FGeodetic::FromDegrees(LatDeg, LonDeg, AltitudeM));
	const FEcef Up = Core::GeodeticSurfaceNormal(FGeodetic::FromDegrees(LatDeg, LonDeg, 0.0));
	const double Lat = LatDeg * Core::DegToRad, Lon = LonDeg * Core::DegToRad;
	const FEcef East{ -std::sin(Lon), std::cos(Lon), 0.0 };
	const FEcef North{ -std::sin(Lat) * std::cos(Lon), -std::sin(Lat) * std::sin(Lon), std::cos(Lat) };
	View.Forward = North;
	View.Right = East;
	View.Up = Up;
	View.VerticalFovRad = 60.0 * Core::DegToRad;
	View.AspectRatio = 16.0 / 9.0;
	View.ScreenHeightPixels = 1080.0;
	View.MaxScreenSpaceError = 4.0;
	View.FrustumMarginFactor = 1.0;
	return View;
}

static void TestSelectionView()
{
	Section("4. La vista di un canale per la selezione");

	const FViewParameters Eye = MakeHorizontalEye(41.5, 12.5, 1000.0);
	const std::vector<FChannel> Three = SideBySide(3, 180.0, 40.0, 1920, 1200);

	const FViewParameters Left = ChannelSelectionView(Eye, Three[0]);
	Check(NearVector(Left.CameraEcef, Eye.CameraEcef, 1e-9), "stessa posizione dell'occhio");
	const double ExpectedAngle = -60.0;
	const double Angle = std::atan2(Left.Forward.Dot(Eye.Right), Left.Forward.Dot(Eye.Forward)) * Core::RadToDeg;
	Check(Near(Angle, ExpectedAngle, 1e-9), "il canale sinistro guarda a -60 gradi", Fmt("%.6f", Angle));
	Check(Near(Left.VerticalFovRad, 40.0 * Core::DegToRad, 1e-12) && Near(Left.ScreenHeightPixels, 1200.0, 1e-12),
		"il campo verticale e l'altezza in pixel del canale");
	Check(Near(Left.AspectRatio, std::tan(30.0 * Core::DegToRad) / std::tan(20.0 * Core::DegToRad), 1e-12),
		"le proporzioni dei 60 x 40 gradi (non quelle dei pixel)");
	Check(Left.MaxScreenSpaceError == Eye.MaxScreenSpaceError && Left.OutOfViewErrorFactor == Eye.OutOfViewErrorFactor,
		"la soglia e i margini sono quelli dell'occhio");

	// Fuori asse: si guarda al centro del frustum.
	FChannel Dome;
	Dome.Yaw = 10.0;
	Dome.Frustum.Left = -10.0;
	Dome.Frustum.Right = 50.0;
	Dome.Frustum.Bottom = -5.0;
	Dome.Frustum.Top = 25.0;
	Dome.Height = 900;
	const FViewParameters Off = ChannelSelectionView(Eye, Dome);
	const double OffYaw = std::atan2(Off.Forward.Dot(Eye.Right), Off.Forward.Dot(Eye.Forward)) * Core::RadToDeg;
	const double OffPitch = std::asin(Off.Forward.Dot(Eye.Up)) * Core::RadToDeg;
	Check(Near(OffYaw, 30.0, 1e-9) && Near(OffPitch, 10.0, 1e-9), "fuori asse: si guarda al centro (10 + 20 a destra, 10 in su)",
		Fmt("%.4f", OffYaw) + Fmt(" / %.4f", OffPitch));

	const FViewParameters At = SelectionViewAt(Eye, Eye.CameraEcef + Eye.Up * 500.0, Eye.Right, Eye.Forward * -1.0, Eye.Up,
		SymmetricFrustum(30.0, 2.0), 600);
	Check(NearVector(At.CameraEcef, Eye.CameraEcef + Eye.Up * 500.0, 1e-9) && NearVector(At.Forward, Eye.Right, 1e-12)
		&& Near(At.ScreenHeightPixels, 600.0, 1e-12), "una vista da un punto e da assi qualsiasi (attaccata a un'entita')");
}

// ===========================================================================
//  Dataset finto: un riquadro attorno a Roma, tutto in memoria.
// ===========================================================================
class FBoxDataset : public ITileAvailability
{
public:
	FBoxDataset(double InWest, double InSouth, double InEast, double InNorth, uint32_t InMaxLevel)
		: West(InWest), South(InSouth), East(InEast), North(InNorth), MaxLevel(InMaxLevel) {}

	bool TileExists(const FTileKey& Key) const override
	{
		if (Key.Level > MaxLevel) { return false; }
		const auto Bounds = Tiles::GetTileBounds(Key.Level, Key.X, Key.Y);
		return !(Bounds.East < West || Bounds.West > East || Bounds.North < South || Bounds.South > North);
	}
	bool GetHeightRange(const FTileKey& Key, double& OutMin, double& OutMax) const override
	{
		if (!TileExists(Key)) { return false; }
		OutMin = 0.0;
		OutMax = 200.0;
		return true;
	}
	bool IsTileLoaded(const FTileKey&) const override { return true; }

private:
	double West, South, East, North;
	uint32_t MaxLevel;
};

/** Il livello della tile scelta che copre un punto (-1 se nessuna). */
static int LevelAt(const FSelectionResult& Result, double LatDeg, double LonDeg)
{
	int Level = -1;
	for (const FSelectedTile& Tile : Result.ToRender)
	{
		const auto Bounds = Tiles::GetTileBounds(Tile.Key.Level, Tile.Key.X, Tile.Key.Y);
		if (LonDeg >= Bounds.West && LonDeg < Bounds.East && LatDeg >= Bounds.South && LatDeg < Bounds.North)
		{
			Level = std::max(Level, static_cast<int>(Tile.Key.Level));
		}
	}
	return Level;
}

static std::set<FTileKey> KeysOf(const FSelectionResult& Result)
{
	std::set<FTileKey> Keys;
	for (const FSelectedTile& Tile : Result.ToRender) { Keys.insert(Tile.Key); }
	return Keys;
}

static void TestMultiSelection()
{
	Section("5. La selezione che vede tutte le viste");

	const FBoxDataset Dataset(12.0, 41.0, 13.0, 42.0, 15);

	// --- Due viste uguali danno la selezione di una ---
	{
		const FViewParameters A = MakeHorizontalEye(41.5, 12.5, 500.0);
		const FViewParameters Pair[2] = { A, A };
		FSelectionResult One, Two;
		SelectTiles(A, Dataset, 0, 15, One);
		SelectTilesMulti(Pair, 2, Dataset, 0, 15, Two);
		Check(!One.ToRender.empty() && KeysOf(One) == KeysOf(Two), "due viste uguali: la stessa selezione di una",
			std::to_string(One.ToRender.size()) + " tile");
		FSelectionResult None;
		SelectTilesMulti(nullptr, 0, Dataset, 0, 15, None);
		Check(None.ToRender.empty() && None.NodesVisited == 0, "nessuna vista: niente");
	}

	// --- Frustum acceso: avanti e dietro, l'unione ---
	{
		const FViewParameters North = MakeHorizontalEye(41.5, 12.5, 500.0);
		FChannel Back;
		Back.Yaw = 180.0;
		Back.Frustum = SymmetricFrustum(2.0 * std::atan(std::tan(30.0 * Core::DegToRad) * 16.0 / 9.0) * Core::RadToDeg, 16.0 / 9.0);
		Back.Height = 1080;
		const FViewParameters South = ChannelSelectionView(North, Back);
		const FViewParameters Both[2] = { North, South };

		FSelectionResult OnlyNorth, OnlySouth, Union;
		SelectTiles(North, Dataset, 0, 15, OnlyNorth);
		SelectTiles(South, Dataset, 0, 15, OnlySouth);
		SelectTilesMulti(Both, 2, Dataset, 0, 15, Union);

		const int NorthAlone = LevelAt(OnlyNorth, 41.48, 12.5), NorthInUnion = LevelAt(Union, 41.48, 12.5);
		const int SouthFront = LevelAt(OnlyNorth, 41.52, 12.5), UnionFront = LevelAt(Union, 41.52, 12.5);
		Check(NorthAlone < 0 && NorthInUnion >= 12, "2 km a sud: la vista a nord non lo vede, l'unione si' (e fine)",
			"livello " + std::to_string(NorthAlone) + " -> " + std::to_string(NorthInUnion));
		Check(UnionFront == SouthFront && SouthFront >= 12, "2 km a nord: lo stesso livello della sola vista a nord",
			"livello " + std::to_string(UnionFront));

		bool bNeverCoarser = true;
		std::string Worst;
		for (int I = -10; I <= 10; ++I)
		{
			for (int J = -10; J <= 10; ++J)
			{
				const double Lat = 41.5 + 0.01 * I, Lon = 12.5 + 0.013 * J;
				const int U = LevelAt(Union, Lat, Lon);
				const int Best = std::max(LevelAt(OnlyNorth, Lat, Lon), LevelAt(OnlySouth, Lat, Lon));
				if (U < Best) { bNeverCoarser = false; Worst = std::to_string(U) + " < " + std::to_string(Best); }
			}
		}
		Check(bNeverCoarser, "su 441 punti l'unione non e' mai piu' grossolana della vista migliore", Worst);

		bool bNothingAside = true;
		for (const FSelectedTile& Tile : Union.ToRender)
		{
			const auto Bounds = Tiles::GetTileBounds(Tile.Key.Level, Tile.Key.X, Tile.Key.Y);
			if (Bounds.West > 12.6 && Bounds.South > 41.48 && Bounds.North < 41.52) { bNothingAside = false; }
		}
		Check(bNothingAside && Union.CulledByFrustum > 0, "di lato, fuori da tutte e due: niente (scartato dai due frusta)",
			std::to_string(Union.CulledByFrustum) + " nodi scartati");
	}

	// --- Una vista lontana: il terreno attorno a lei si affina ---
	{
		const FViewParameters Main = MakeHorizontalEye(41.2, 12.2, 300.0);
		FViewParameters Far = MakeHorizontalEye(41.8, 12.8, 300.0);
		Far.Forward = (Core::GeodeticToEcef(FGeodetic::FromDegrees(41.8, 12.8, 0.0)) - Far.CameraEcef).Normalized();
		Far.Up = CrossOf(Far.Right, Far.Forward).Normalized();
		const FViewParameters Both[2] = { Main, Far };

		FSelectionResult Alone, Together;
		SelectTiles(Main, Dataset, 0, 15, Alone);
		SelectTilesMulti(Both, 2, Dataset, 0, 15, Together);
		const int Before = LevelAt(Alone, 41.8, 12.8), After = LevelAt(Together, 41.8, 12.8);
		const int MainBefore = LevelAt(Alone, 41.21, 12.2), MainAfter = LevelAt(Together, 41.21, 12.2);
		Check(Before >= 0 && After >= 14 && After >= Before + 4, "80 km piu' in la': da grossolano a fine sotto la seconda vista",
			"livello " + std::to_string(Before) + " -> " + std::to_string(After));
		Check(MainAfter == MainBefore, "sotto la vista principale non cambia niente", "livello " + std::to_string(MainAfter));
	}

	// --- Oltre l'orizzonte della vista principale: l'orizzonte e' di ogni vista ---
	{
		const FViewParameters Ground = MakeHorizontalEye(41.2, 12.2, 2.0);
		FViewParameters Far = MakeHorizontalEye(41.8, 12.8, 300.0);
		Far.Forward = (Core::GeodeticToEcef(FGeodetic::FromDegrees(41.8, 12.8, 0.0)) - Far.CameraEcef).Normalized();
		Far.Up = CrossOf(Far.Right, Far.Forward).Normalized();
		const FViewParameters Both[2] = { Ground, Far };

		FSelectionResult Alone, Together;
		SelectTiles(Ground, Dataset, 0, 15, Alone);
		SelectTilesMulti(Both, 2, Dataset, 0, 15, Together);
		const int Before = LevelAt(Alone, 41.8, 12.8), After = LevelAt(Together, 41.8, 12.8);
		Check(Alone.CulledByHorizon > 0 && Before < 8 && After >= 14,
			"a 2 m da terra 80 km sono oltre l'orizzonte; la seconda vista li vede (e fini)",
			"livello " + std::to_string(Before) + " -> " + std::to_string(After) + ", " + std::to_string(Alone.CulledByHorizon)
				+ " nodi dietro l'orizzonte");
	}

	// --- Il canale laterale non e' "fuori vista" ---
	{
		FViewParameters Eye = MakeHorizontalEye(41.5, 12.5, 300.0);
		Eye.bFrustumCulling = false;
		Eye.OutOfViewErrorFactor = 4.0;
		Eye.FrustumMarginFactor = 1.2;
		Eye.OutOfViewMarginFactor = 1.6;

		FChannel Side;
		Side.Yaw = 90.0;
		Side.Frustum = SymmetricFrustum(2.0 * std::atan(std::tan(30.0 * Core::DegToRad) * 16.0 / 9.0) * Core::RadToDeg, 16.0 / 9.0);
		Side.Height = 1080;
		const FViewParameters Both[2] = { Eye, ChannelSelectionView(Eye, Side) };

		FSelectionResult Alone, Together, LookingEast;
		SelectTiles(Eye, Dataset, 0, 15, Alone);
		SelectTilesMulti(Both, 2, Dataset, 0, 15, Together);
		SelectTiles(Both[1], Dataset, 0, 15, LookingEast);

		// Due punti a 3 km: uno davanti (nord), uno di lato (est).
		const double LatFront = 41.5 + 3000.0 / 111000.0;
		const double LonSide = 12.5 + 3000.0 / (111000.0 * std::cos(41.5 * Core::DegToRad));
		const int Front = LevelAt(Alone, LatFront, 12.5), SideAlone = LevelAt(Alone, 41.5, LonSide);
		const int SideTogether = LevelAt(Together, 41.5, LonSide), FrontTogether = LevelAt(Together, LatFront, 12.5);
		Check(SideAlone + 2 <= Front, "con la sola vista principale, di lato e' piu' grossolano (fattore 4: due livelli)",
			std::to_string(SideAlone) + " contro " + std::to_string(Front));
		const int SideReference = LevelAt(LookingEast, 41.5, LonSide);
		Check(SideTogether == SideReference && SideTogether > SideAlone,
			"con il canale laterale, di lato e' fine come se la camera guardasse la'",
			std::to_string(SideAlone) + " -> " + std::to_string(SideTogether) + " (guardando a est " + std::to_string(SideReference) + ")");
		Check(FrontTogether == Front, "davanti non cambia niente", std::to_string(FrontTogether));
		Check(Together.ToRender.size() > Alone.ToRender.size(), "costa qualche tile in piu'",
			std::to_string(Alone.ToRender.size()) + " -> " + std::to_string(Together.ToRender.size()));
	}

	// --- L'isteresi resta per vista ---
	{
		const FViewParameters A = MakeHorizontalEye(41.5, 12.5, 500.0);
		FSelectionResult First;
		SelectTiles(A, Dataset, 0, 15, First);
		const std::unordered_set<FTileKey> Previous(First.Refined.begin(), First.Refined.end());
		// Un chilometro indietro l'errore cala: qualche nodo raffinato resta tale solo per l'isteresi.
		FViewParameters Moved = MakeHorizontalEye(41.5 - 0.009, 12.5, 500.0);
		FSelectionResult Fresh;
		SelectTiles(Moved, Dataset, 0, 15, Fresh);
		Moved.PreviouslyRefined = &Previous;
		const FViewParameters Pair[2] = { Moved, Moved };
		FSelectionResult Single, Double;
		SelectTiles(Moved, Dataset, 0, 15, Single);
		SelectTilesMulti(Pair, 2, Dataset, 0, 15, Double);
		Check(Single.Refined.size() > Fresh.Refined.size(), "un chilometro indietro, l'isteresi tiene raffinato qualche nodo in piu'",
			std::to_string(Fresh.Refined.size()) + " -> " + std::to_string(Single.Refined.size()));
		Check(KeysOf(Single) == KeysOf(Double) && Single.Refined.size() == Double.Refined.size(),
			"con l'isteresi due viste uguali danno ancora la selezione di una");
	}
}

int main()
{
	TestProjection();
	TestChannels();
	TestBasis();
	TestSelectionView();
	TestMultiSelection();

	std::printf("\n RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	return GFailed == 0 ? 0 : 1;
}
