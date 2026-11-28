// =============================================================================
//  Test delle collisioni e delle interrogazioni (docs/modelli-design.md, M5),
//  senza Unreal.
//
//  Le forme (scatole, capsule, sfere) a coppie: i casi fatti a mano (le
//  misure si sanno) e mille configurazioni a caso confrontate con la forza
//  bruta (punti dentro tutte e due). I segmenti contro le forme. Le forme
//  del modello (da sole, dal descrittore, che seguono le parti), la
//  griglia (le stesse coppie della forza bruta), l'energia, gli eventi che
//  si dicono una volta. E il terreno: HAT, il segmento che lo colpisce, la
//  normale di un pendio, la collina che toglie la vista.
// =============================================================================
#include "Entities/TerrainQuery.h"
#include "Models/Collision.h"
#include "Models/ModelRig.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace GeoWorld;
using namespace GeoWorld::Models;

static int GPassed = 0, GFailed = 0;

static void Check(bool bCondition, const std::string& What, const std::string& Detail = {})
{
	if (bCondition) { ++GPassed; std::printf("  [ ok ] %s%s%s\n", What.c_str(), Detail.empty() ? "" : "  -> ", Detail.c_str()); }
	else { ++GFailed; std::printf("  [FAIL] %s%s%s\n", What.c_str(), Detail.empty() ? "" : "  -> ", Detail.c_str()); }
}

static void Section(const char* Title) { std::printf("\n== %s ==\n", Title); }

static std::string Fmt(const char* Format, double A, double B = 0.0, double C = 0.0, double D = 0.0)
{
	char Buffer[240];
	std::snprintf(Buffer, sizeof(Buffer), Format, A, B, C, D);
	return Buffer;
}

static FWorldShape Box(double X, double Y, double Z, double Hx, double Hy, double Hz, double YawDeg = 0.0, double PitchDeg = 0.0, double RollDeg = 0.0)
{
	FWorldShape S;
	S.Type = EShapeType::Box;
	S.Center[0] = X; S.Center[1] = Y; S.Center[2] = Z;
	S.Half[0] = Hx; S.Half[1] = Hy; S.Half[2] = Hz;
	const FAffine R = ActorRotation(YawDeg, PitchDeg, RollDeg);
	for (int A = 0; A < 3; ++A) { for (int I = 0; I < 3; ++I) { S.Axis[A][I] = R.M[I][A]; } }
	return S;
}

static FWorldShape Capsule(double X, double Y, double Z, double HalfLength, double Radius, double YawDeg = 0.0, double PitchDeg = 0.0)
{
	FWorldShape S = Box(X, Y, Z, HalfLength, 0.0, 0.0, YawDeg, PitchDeg);
	S.Type = EShapeType::Capsule;
	S.Radius = Radius;
	return S;
}

/** Il punto e' dentro la forma? (per la forza bruta) */
static bool Inside(const FWorldShape& S, const double P[3])
{
	double D[3] = { P[0] - S.Center[0], P[1] - S.Center[1], P[2] - S.Center[2] };
	if (S.Type == EShapeType::Box)
	{
		for (int A = 0; A < 3; ++A)
		{
			const double T = D[0] * S.Axis[A][0] + D[1] * S.Axis[A][1] + D[2] * S.Axis[A][2];
			if (std::fabs(T) > S.Half[A]) { return false; }
		}
		return true;
	}
	const double T = std::clamp(D[0] * S.Axis[0][0] + D[1] * S.Axis[0][1] + D[2] * S.Axis[0][2], -S.Half[0], S.Half[0]);
	for (int I = 0; I < 3; ++I) { D[I] -= S.Axis[0][I] * T; }
	return D[0] * D[0] + D[1] * D[1] + D[2] * D[2] <= S.Radius * S.Radius;
}

/** Un punto di A dentro B? Una griglia nel contenitore di A. */
static bool BruteOverlap(const FWorldShape& A, const FWorldShape& B)
{
	const int N = 18;
	const double Reach = A.Type == EShapeType::Box ? std::sqrt(A.Half[0] * A.Half[0] + A.Half[1] * A.Half[1] + A.Half[2] * A.Half[2]) : A.Half[0] + A.Radius;
	for (int I = 0; I <= N; ++I)
		for (int J = 0; J <= N; ++J)
			for (int K = 0; K <= N; ++K)
			{
				const double P[3] = { A.Center[0] + Reach * (2.0 * I / N - 1.0), A.Center[1] + Reach * (2.0 * J / N - 1.0), A.Center[2] + Reach * (2.0 * K / N - 1.0) };
				if (Inside(A, P) && Inside(B, P)) { return true; }
			}
	return false;
}

static void TestShapes()
{
	Section("Le forme a coppie");
	FContact C;
	const FWorldShape Unit = Box(0, 0, 0, 1, 1, 1);
	const bool bPair = OverlapShapes(Unit, Box(1.8, 0, 0, 1, 1, 1), C);
	Check(bPair && std::fabs(C.Depth - 0.2) < 1e-9 && std::fabs(C.Normal[0] - 1.0) < 1e-9,
		"due scatole compenetrate di 20 cm: profondita' 0,2, normale da A verso B", Fmt("%.3f, normale %.2f %.2f %.2f", C.Depth, C.Normal[0], C.Normal[1], C.Normal[2]));
	Check(!OverlapShapes(Unit, Box(2.1, 0, 0, 1, 1, 1), C), "staccate di 10 cm: niente");
	Check(OverlapShapes(Unit, Box(2.3, 0, 0, 1, 1, 1, 45.0), C) && !OverlapShapes(Unit, Box(2.5, 0, 0, 1, 1, 1, 45.0), C),
		"una scatola girata di 45 gradi: lo spigolo arriva a 2,3 - 1,414 (tocca) e non a 2,5 - 1,414");
	Check(OverlapShapes(Capsule(0, 0, 0, 2, 0.6), Capsule(0, 1.0, 0, 2, 0.6), C) && std::fabs(C.Depth - 0.2) < 1e-9
		&& !OverlapShapes(Capsule(0, 0, 0, 2, 0.4), Capsule(0, 1.0, 0, 2, 0.4), C),
		"due capsule parallele a 1 m: con raggio 0,6 si toccano di 20 cm, con 0,4 no");
	const bool bSphere = OverlapShapes(Unit, Capsule(1.5, 0, 0, 0, 0.6), C);
	Check(bSphere && std::fabs(C.Depth - 0.1) < 1e-6 && C.Normal[0] > 0.999,
		"una sfera (capsula lunga 0) contro la scatola: 10 cm, normale verso la sfera", Fmt("%.4f", C.Depth));
	Check(OverlapShapes(Capsule(1.5, 0, 0, 0, 0.6), Unit, C) && C.Normal[0] < -0.999, "a ruoli scambiati la normale si gira");
	Check(OverlapShapes(Unit, Capsule(0, 0, 0, 5, 0.1, 0.0, 90.0), C), "una capsula che attraversa la scatola (dritta in piedi)");
	Check(!OverlapShapes(Unit, Capsule(0, 0, 1.5, 5, 0.4), C) && OverlapShapes(Unit, Capsule(0, 0, 1.5, 5, 0.6), C),
		"una capsula lunga sopra la scatola: a 1,5 di quota tocca con raggio 0,6 e non con 0,4");

	// Mille configurazioni a caso contro la forza bruta.
	std::mt19937 Random(7);
	std::uniform_real_distribution<double> Pos(-2.5, 2.5), Size(0.2, 1.5), Angle(-180.0, 180.0);
	int Disagree = 0, Overlaps = 0;
	for (int Case = 0; Case < 1000; ++Case)
	{
		const bool bCapA = Case % 3 == 1, bCapB = Case % 3 == 2;
		const FWorldShape A = bCapA ? Capsule(0, 0, 0, Size(Random), Size(Random) * 0.6, Angle(Random), Angle(Random) * 0.5)
			: Box(0, 0, 0, Size(Random), Size(Random), Size(Random), Angle(Random), Angle(Random) * 0.5, Angle(Random));
		const FWorldShape B = bCapB ? Capsule(Pos(Random), Pos(Random), Pos(Random), Size(Random), Size(Random) * 0.6, Angle(Random), Angle(Random) * 0.5)
			: Box(Pos(Random), Pos(Random), Pos(Random), Size(Random), Size(Random), Size(Random), Angle(Random), Angle(Random) * 0.5, Angle(Random));
		const bool bTest = OverlapShapes(A, B, C);
		const bool bBrute = BruteOverlap(A, B) || BruteOverlap(B, A);
		// La forza bruta puo' non vedere un tocco sottile (la griglia): conta solo se dice "si'" e il test "no".
		if (bBrute && !bTest) { ++Disagree; }
		if (bTest && !bBrute && C.Depth > 0.15) { ++Disagree; }
		if (bTest) { ++Overlaps; }
	}
	Check(Disagree == 0 && Overlaps > 200 && Overlaps < 900, "mille coppie a caso (scatole girate, capsule): d'accordo con la forza bruta",
		Fmt("%.0f disaccordi, %.0f contatti", Disagree, Overlaps));
}

static void TestSegments()
{
	Section("I segmenti");
	double T = 0.0, N[3];
	const double A[3] = { -5, 0, 0 }, B[3] = { 5, 0, 0 };
	const bool bBox = SegmentShape(Box(0, 0, 0, 1, 1, 1), A, B, T, N);
	Check(bBox && std::fabs(T - 0.4) < 1e-12 && N[0] < -0.999,
		"contro una scatola: entra a x = -1 (t 0,4), la normale guarda indietro", Fmt("t %.4f", T));
	const bool bTurned = SegmentShape(Box(0, 0, 0, 1, 1, 1, 45.0), A, B, T, N);
	Check(bTurned && std::fabs(T * 10.0 - 5.0 + std::sqrt(2.0)) < 1e-9,
		"contro la scatola girata: entra dallo spigolo, a -1,414", Fmt("x %.4f", T * 10.0 - 5.0));
	const double C0[3] = { -5, 2, 0 }, C1[3] = { 5, 2, 0 };
	Check(!SegmentShape(Box(0, 0, 0, 1, 1, 1), C0, C1, T, N), "di fianco: niente");
	const double Short[3] = { -5, 0, 0 }, ShortEnd[3] = { -2, 0, 0 };
	Check(!SegmentShape(Box(0, 0, 0, 1, 1, 1), Short, ShortEnd, T, N), "troppo corto per arrivarci: niente");
	const double In0[3] = { 0.2, 0, 0 }, In1[3] = { 5, 0, 0 };
	Check(SegmentShape(Box(0, 0, 0, 1, 1, 1), In0, In1, T, N) && T == 0.0, "parte dentro: colpisce subito");
	const FWorldShape Cap = Capsule(0, 0, 0, 2, 0.5);
	const double S0[3] = { 0, -5, 0 }, S1[3] = { 0, 5, 0 };
	const bool bSide = SegmentShape(Cap, S0, S1, T, N);
	Check(bSide && std::fabs(T - 0.45) < 1e-9 && N[1] < -0.999, "contro il fianco di una capsula: y = -0,5", Fmt("t %.4f", T));
	const bool bCap = SegmentShape(Cap, A, B, T, N);
	Check(bCap && std::fabs(T - 0.25) < 1e-9 && N[0] < -0.999, "lungo l'asse: la calotta a x = -2,5", Fmt("t %.4f", T));
	const double D0[3] = { 0, -5, 0.6 }, D1[3] = { 0, 5, 0.6 };
	Check(!SegmentShape(Cap, D0, D1, T, N), "appena sopra (0,6 con raggio 0,5): niente");
	std::vector<FWorldShape> Two = { Box(3, 0, 0, 1, 1, 1), Box(-3, 0, 0, 1, 1, 1) };
	Two[0].Part = 1;
	Two[1].Part = 2;
	int32_t Part = -1;
	Check(SegmentEntity(Two, A, B, T, N, Part) && Part == 2 && std::fabs(T - 0.1) < 1e-12, "fra le forme di un'entita': la prima che incontra");
}

/** Un rig piccolo: la radice e una torretta tenuta (alta 2 m), con la geometria. */
static FModelRig SmallRig()
{
	FModelRig Rig;
	FRigPart Root;
	Root.Name = "radice";
	Root.bHasBounds = true;
	Root.BoundsMin[0] = -3; Root.BoundsMin[1] = -1.5; Root.BoundsMin[2] = 0;
	Root.BoundsMax[0] = 3; Root.BoundsMax[1] = 1.5; Root.BoundsMax[2] = 1.5;
	FRigSection Section;
	Section.Indices = { 0, 1, 2 };
	Section.Vertices.resize(3);
	Root.Sections.push_back(Section);
	Rig.Parts.push_back(Root);
	FRigPart Turret = Root;
	Turret.Name = "torretta";
	Turret.Parent = 0;
	Turret.bArticulated = true;
	Turret.Rest = FAffine::Translation(0, 0, 2);
	Turret.BoundsMin[0] = -1; Turret.BoundsMin[1] = -1; Turret.BoundsMin[2] = -0.4;
	Turret.BoundsMax[0] = 1; Turret.BoundsMax[1] = 1; Turret.BoundsMax[2] = 0.4;
	Rig.Parts.push_back(Turret);
	return Rig;
}

static void TestModelShapes()
{
	Section("Le forme del modello");
	const FModelRig Rig = SmallRig();
	const FCollisionModel Auto = AutoCollisionShapes(Rig);
	Check(Auto.Shapes.size() == 2 && std::fabs(Auto.Shapes[0].Half[0] - 3.0) < 1e-12 && std::fabs(Auto.Shapes[0].Local.T[2] - 0.75) < 1e-12
		&& Auto.Shapes[1].Part == 1, "da sole: la scatola della geometria di ogni parte");

	const std::string Text = R"({ "collision": { "mass": 42000, "shapes": [
	    { "part": "torretta", "type": "box", "center": [1, 0, 2], "size": [2, 1, 0.5], "yaw": 0 },
	    { "part": "torretta", "type": "capsule", "from": [1, 0, 2], "to": [5, 0, 2], "radius": 0.1 },
	    { "part": "radice", "type": "sphere", "center": [0, 0, 0.5], "radius": 0.8 },
	    { "part": "nessuna", "type": "box", "center": [0, 0, 0], "size": [1, 1, 1] },
	    { "part": "radice", "type": "cono" },
	    { "part": "radice", "type": "box", "center": [0, 0] }
	  ] } })";
	Json::FValue Root;
	std::string Error;
	FCollisionModel Desc;
	const bool bParsed = Json::Parse(Text, Root, Error) && ParseCollisionSection(Root["collision"], Rig, Desc);
	Check(bParsed && Desc.Shapes.size() == 4 && Desc.Warnings.size() == 3 && std::fabs(Desc.MassKg - 42000.0) < 1e-9,
		"dal descrittore: 4 forme (una nella radice perche' la parte non c'e'), 2 sbagliate saltate, la massa",
		Fmt("%.0f forme, %.0f avvisi", static_cast<double>(Desc.Shapes.size()), static_cast<double>(Desc.Warnings.size())));
	if (!bParsed || Desc.Shapes.size() < 2) { return; }
	Check(std::fabs(Desc.Shapes[0].Local.T[0] - 1.0) < 1e-12 && std::fabs(Desc.Shapes[0].Local.T[2]) < 1e-12,
		"le coordinate del rig diventano della parte: il centro a 2 m d'altezza e' l'origine della torretta");

	// A riposo, nel mondo (qui il mondo e' la radice spostata di 100 m in su): le coordinate tornano.
	FRigState State = DefaultRigState(Rig);
	const FAffine Up100 = FAffine::Translation(0, 0, 100);
	std::vector<FWorldShape> World = PlaceShapes(Desc, &Rig, &State, Up100);
	Check(std::fabs(World[0].Center[0] - 1.0) < 1e-9 && std::fabs(World[0].Center[2] - 102.0) < 1e-9 && std::fabs(World[1].Half[0] - 2.0) < 1e-9,
		"nel mondo a riposo: la scatola a (1, 0, 102), la capsula lunga 4 m");
	// La torretta gira di 90 gradi a destra (attorno al suo perno, l'origine): la scatola e la canna la seguono.
	State.Extra[1][EMotion::Yaw] = 90.0;
	World = PlaceShapes(Desc, &Rig, &State, Up100);
	Check(std::fabs(World[0].Center[0]) < 1e-9 && std::fabs(World[0].Center[1] - 1.0) < 1e-9 && std::fabs(World[1].Center[1] - 3.0) < 1e-9
		&& std::fabs(std::fabs(World[1].Axis[0][1]) - 1.0) < 1e-9,
		"la torretta girata di 90 a destra: la scatola e la canna guardano a destra", Fmt("%.3f %.3f", World[1].Center[0], World[1].Center[1]));
	// Il mondo girato e scalato: la scala passa alle misure.
	const FAffine Scaled = FAffine::Scale(2, 2, 2);
	const std::vector<FWorldShape> Big = PlaceShapes(Auto, &Rig, &State, Scaled);
	Check(std::fabs(Big[0].Half[0] - 6.0) < 1e-9 && std::fabs(Big[0].Axis[0][0] - 1.0) < 1e-12, "una parte scalata: gli assi restano versori, le misure crescono");

	// Le scatole della tabella dei modelli.
	const FCollisionModel Boxes = BoxCollisionShapes({ { 0.0, 0.0, 0.75, 4.5, 1.8, 1.5 } });
	Check(Boxes.Shapes.size() == 1 && std::fabs(Boxes.Shapes[0].Half[0] - 2.25) < 1e-12, "le scatole della tabella dei modelli");

	double Center[3], Radius = 0.0;
	BoundingSphere(PlaceShapes(Auto, &Rig, &State, FAffine::Identity()), Center, Radius);
	Check(Radius > 3.3 && Radius < 5.0, "la sfera che contiene tutto", Fmt("%.2f m", Radius));
}

static void TestBroadPhase()
{
	Section("Chi e' vicino a chi, l'energia, gli eventi");
	std::mt19937 Random(11);
	std::uniform_real_distribution<double> Pos(-500.0, 500.0), Size(1.0, 40.0);
	std::vector<std::array<double, 4>> Spheres;
	for (int I = 0; I < 400; ++I) { Spheres.push_back({ Pos(Random), Pos(Random), Pos(Random) * 0.1, Size(Random) }); }
	const std::vector<std::pair<int32_t, int32_t>> Grid = FindPairs(Spheres, 50.0);
	std::vector<std::pair<int32_t, int32_t>> Brute;
	for (int32_t I = 0; I < 400; ++I)
	{
		for (int32_t J = I + 1; J < 400; ++J)
		{
			const double D[3] = { Spheres[I][0] - Spheres[J][0], Spheres[I][1] - Spheres[J][1], Spheres[I][2] - Spheres[J][2] };
			if (D[0] * D[0] + D[1] * D[1] + D[2] * D[2] <= (Spheres[I][3] + Spheres[J][3]) * (Spheres[I][3] + Spheres[J][3])) { Brute.emplace_back(I, J); }
		}
	}
	Check(Grid == Brute && !Brute.empty(), "400 entita' a caso: la griglia trova le stesse coppie della forza bruta",
		Fmt("%.0f coppie", static_cast<double>(Brute.size())));

	std::vector<FWorldShape> A = { Box(0, 0, 0, 1, 1, 1), Box(0, 0, 3, 1, 1, 1) };
	A[1].Part = 7;
	std::vector<FWorldShape> B = { Box(1.9, 0, 0, 1, 1, 1), Box(1.5, 0, 3, 1, 1, 1) };
	B[1].Part = 9;
	FContact C;
	int32_t PartA = -1, PartB = -1;
	Check(OverlapEntities(A, B, C, PartA, PartB) && PartA == 7 && PartB == 9 && std::fabs(C.Depth - 0.5) < 1e-9, "fra due entita': il contatto piu' profondo, con le sue parti");

	Check(std::fabs(DefaultMassKg(1, 1, 4.5) - 1500.0) < 1e-9 && std::fabs(DefaultMassKg(1, 1, 9.0) - 12000.0) < 1e-9, "le masse di serie (lunga il doppio: otto volte)");
	Check(std::fabs(ImpactEnergyJ(1500.0, 1500.0, 10.0) - 37500.0) < 1e-9 && std::fabs(ImpactEnergyJ(1500.0, 0.0, 10.0) - 75000.0) < 1e-9,
		"l'energia: due auto a 10 m/s 37,5 kJ; contro il terreno (massa infinita) 75 kJ");

	FContactTracker Tracker;
	Check(Tracker.Update({ { 1, 2 }, { 3, 4 } }).size() == 2, "due contatti nuovi: due eventi");
	Check(Tracker.Update({ { 2, 1 }, { 3, 4 } }).empty(), "gli stessi (anche al contrario): nessun evento");
	Check(Tracker.Update({ { 3, 4 } }).empty() && Tracker.Update({ { 1, 2 }, { 3, 4 } }).size() == 1, "si staccano e si ritoccano: di nuovo un evento");
}

// --- Il terreno -------------------------------------------------------------

static const double GLat0 = 45.0, GLon0 = 7.5;

/** Metri a nord e a est del punto di riferimento (la sfera basta per qualche km). */
static void LocalMetres(double LatDeg, double LonDeg, double& North, double& East)
{
	North = (LatDeg - GLat0) * Core::DegToRad * 6371000.0;
	East = (LonDeg - GLon0) * Core::DegToRad * 6371000.0 * std::cos(GLat0 * Core::DegToRad);
}

static Core::FEcef At(double North, double East, double Height)
{
	const double LatDeg = GLat0 + North / (Core::DegToRad * 6371000.0);
	const double LonDeg = GLon0 + East / (Core::DegToRad * 6371000.0 * std::cos(GLat0 * Core::DegToRad));
	return Core::GeodeticToEcef(Core::FGeodetic::FromRadians(LatDeg * Core::DegToRad, LonDeg * Core::DegToRad, Height));
}

static void TestTerrain()
{
	Section("Il terreno");
	const Entities::FGroundSampler Flat = [](double, double, double& H) { H = 100.0; return true; };
	double Hat = 0.0;
	const bool bHat = Entities::HeightAboveTerrain(At(0, 0, 150), Flat, Hat);
	Check(bHat && std::fabs(Hat - 50.0) < 1e-6, "HAT: 150 m su un terreno a 100: 50 m", Fmt("%.4f", Hat));
	Entities::FTerrainHit Hit;
	const bool bDown = Entities::SegmentTerrain(At(0, 0, 200), At(0, 0, 0), Flat, 5.0, Hit);
	Check(bDown && std::fabs(Hit.DistanceM - 100.0) < 0.01,
		"un segmento che scende da 200 m: colpisce a 100 m", Fmt("dopo %.3f m", Hit.DistanceM));
	const Core::FGeodetic G = Core::EcefToGeodetic(Hit.Point);
	Check(std::fabs(G.HeightM - 100.0) < 0.01, "il punto colpito e' sul terreno", Fmt("quota %.3f", G.HeightM));
	const Core::FEcef Up = At(0, 0, 1) - At(0, 0, 0);
	Check(Hit.Normal.Dot(Up * (1.0 / Up.Length())) > 0.9999, "sul piano la normale e' l'alto");

	// Un pendio che sale verso nord del 50%: la normale e' inclinata di atan(0,5) = 26,6 gradi, verso sud.
	const Entities::FGroundSampler Slope = [](double Lat, double Lon, double& H) { double N, E; LocalMetres(Lat, Lon, N, E); H = 100.0 + 0.5 * N; return true; };
	Check(Entities::SegmentTerrain(At(0, 0, 300), At(0, 0, 0), Slope, 5.0, Hit), "sul pendio");
	const Core::FEcef North = At(1, 0, 0) - At(0, 0, 0);
	const double Tilt = std::acos(std::clamp(Hit.Normal.Dot(Up * (1.0 / Up.Length())), -1.0, 1.0)) / Core::DegToRad;
	Check(std::fabs(Tilt - 26.565) < 0.2 && Hit.Normal.Dot(North) < 0.0, "la normale del pendio: 26,6 gradi, verso valle", Fmt("%.2f gradi", Tilt));

	// Una collina alta 500 m fra due punti a 10 km: a 100 m di quota non si vedono, a 1000 si'.
	const Entities::FGroundSampler Hill = [](double Lat, double Lon, double& H)
	{
		double N, E;
		LocalMetres(Lat, Lon, N, E);
		H = 50.0 + 500.0 * std::exp(-(N * N + E * E) / (1000.0 * 1000.0));
		return true;
	};
	const bool bHill = Entities::SegmentTerrain(At(-5000, 0, 100), At(5000, 0, 100), Hill, 20.0, Hit);
	Check(bHill && Hit.DistanceM > 3000.0 && Hit.DistanceM < 5000.0,
		"la collina toglie la vista a 100 m di quota", Fmt("colpita dopo %.0f m", Hit.DistanceM));
	Check(!Entities::SegmentTerrain(At(-5000, 0, 1000), At(5000, 0, 1000), Hill, 20.0, Hit), "a 1000 m si vede sopra");
	Check(Entities::SegmentTerrain(At(0, 0, 10), At(100, 0, 1000), Hill, 5.0, Hit) && Hit.T == 0.0, "un segmento che parte sotto il suolo lo colpisce subito");
	const Entities::FGroundSampler Missing = [](double, double, double&) { return false; };
	Check(!Entities::SegmentTerrain(At(0, 0, 200), At(0, 0, -200), Missing, 5.0, Hit) && !Entities::HeightAboveTerrain(At(0, 0, 0), Missing, Hat),
		"dove il terreno non c'e' (tile non caricate) non si colpisce niente");
}

int main()
{
	std::printf("=====================================================\n");
	std::printf(" GeoModels -- collisioni e interrogazioni (M5)\n");
	std::printf("=====================================================\n");
	TestShapes();
	TestSegments();
	TestModelShapes();
	TestBroadPhase();
	TestTerrain();
	std::printf("\n=====================================================\n");
	std::printf(" RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	std::printf("=====================================================\n");
	return GFailed == 0 ? 0 : 1;
}
