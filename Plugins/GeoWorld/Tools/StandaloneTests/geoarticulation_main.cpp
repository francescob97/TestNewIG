// =============================================================================
//  Test delle articolazioni (docs/modelli-design.md, M3), senza Unreal.
//
//  Un carro costruito qui, nodo per nodo, negli assi di OpenFlight: una
//  torretta (un DOF con i limiti) con la canna, un radar che NON e' un DOF (un
//  nodo che il descrittore nomina), un rotore, una ruota, una sequenza che
//  lampeggia. E poi: le convenzioni (DIS a destra, OpenFlight a sinistra), i
//  limiti, le velocita' integrate, le regole procedurali, le curve, le
//  sequenze, la catenaria, i punti di attacco e i cavi che seguono le parti,
//  il descrittore (letto, sbagliato, automatico), il registro (articolazioni
//  a pezzi e complete, l'aggancio a un'entita' madre).
//
//  E il descrittore d'esempio (TestData/blender_tank.geoworld.json) sul carro
//  esportato da Blender (TestData/blender_tank.glb): se i due file si passano
//  sulla riga di comando (ctest lo fa), si controlla che si aggancino senza
//  avvisi e che torretta, canna, cavo e rinculo si muovano dove devono.
//
//      geoarticulation_tests [blender_tank.glb blender_tank.geoworld.json]
// =============================================================================
#include "Entities/EntityRegistry.h"
#include "Models/Articulation.h"
#include "Models/Collision.h"
#include "Models/Damage.h"
#include "Models/ModelDescriptor.h"
#include "Models/ModelLoader.h"
#include "Models/ModelRig.h"
#include "Models/RigDrive.h"
#include "Models/Thermal.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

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

static bool Near(double A, double B, double Tolerance = 1e-6) { return std::fabs(A - B) <= Tolerance; }

static bool Near3(const double P[3], double X, double Y, double Z, double Tolerance = 1e-5)
{
	return Near(P[0], X, Tolerance) && Near(P[1], Y, Tolerance) && Near(P[2], Z, Tolerance);
}

// --- Il carro, negli assi di OpenFlight (x destra, y avanti, z alto) ---------------

static FModelVertex V(double X, double Y, double Z)
{
	FModelVertex Out;
	Out.P[0] = X; Out.P[1] = Y; Out.P[2] = Z;
	return Out;
}

static FModel BuildTank()
{
	FModel M;
	M.Axes = FAxisConvention::OpenFlight();
	FModelMaterial Grey;
	Grey.Name = "grigio";
	const int32_t Mat = M.FindOrAddMaterial(Grey);
	const int32_t Hull = M.AddNode(0, ENodeKind::Group, "scafo");
	M.AddPolygon(Hull, Mat, { V(-1.5, -3, 0), V(1.5, -3, 0), V(1.5, 3, 0), V(-1.5, 3, 0) });

	// La torretta: un DOF con l'origine a 2 m d'altezza, gli assi del modello.
	const int32_t Turret = M.AddNode(Hull, ENodeKind::Dof, "turret");
	FDof& D = M.Nodes[static_cast<size_t>(Turret)].Dof;
	D.Frame = FAffine::Translation(0, 0, 2);
	D.Rotate[2] = FDofAxis{ -180, 180, 0, 0 };   // imbardata (matematica)
	D.Rotate[0] = FDofAxis{ -10, 20, 0, 0 };     // beccheggio
	// La canna: un triangolo dalla torretta a 3 m in avanti (y), a 2 m d'altezza.
	M.AddPolygon(Turret, Mat, { V(-0.1, 0, 2), V(0.1, 0, 2), V(0, 3, 2) });

	// Il radar: NON e' un DOF. Una lastra centrata in (1, -1, 3) (a destra, dietro, in alto).
	const int32_t Radar = M.AddNode(Hull, ENodeKind::Group, "radar");
	M.AddPolygon(Radar, Mat, { V(1, -1.5, 3), V(1.5, -1, 3), V(1, -0.5, 3), V(0.5, -1, 3) });

	const int32_t Rotor = M.AddNode(Hull, ENodeKind::Group, "main_rotor");
	M.AddPolygon(Rotor, Mat, { V(-4, -0.1, 4), V(4, -0.1, 4), V(4, 0.1, 4), V(-4, 0.1, 4) });

	// Una ruota di 1 m di diametro.
	const int32_t Wheel = M.AddNode(Hull, ENodeKind::Group, "wheel_fl");
	M.AddPolygon(Wheel, Mat, { V(-1.6, 2, 0), V(-1.6, 3, 0), V(-1.6, 3, 1), V(-1.6, 2, 1) });

	// Una sequenza di due fotogrammi, un giro al secondo.
	const int32_t Blink = M.AddNode(Hull, ENodeKind::Sequence, "lampeggio");
	M.Nodes[static_cast<size_t>(Blink)].LoopDuration = 1.0f;
	const int32_t On = M.AddNode(Blink, ENodeKind::Group, "acceso");
	M.AddPolygon(On, Mat, { V(0, -3, 1), V(0.2, -3, 1), V(0.2, -3, 1.2) });
	const int32_t Off = M.AddNode(Blink, ENodeKind::Group, "spento");
	M.AddPolygon(Off, Mat, { V(0, -3, 1), V(0.2, -3, 1), V(0.2, -3, 1.3) });
	return M;
}

/** Il vertice di una parte piu' lontano dall'origine della parte, in avanti (X massima). */
static const FRigVertex* Foremost(const FRigPart& Part)
{
	const FRigVertex* Best = nullptr;
	for (const FRigSection& S : Part.Sections) { for (const FRigVertex& Vx : S.Vertices) { if (!Best || Vx.P[0] > Best->P[0]) { Best = &Vx; } } }
	return Best;
}

static void InRoot(const FModelRig& Rig, const FRigState& State, int32_t Part, const double Local[3], double Out[3])
{
	PartToRoot(Rig, State, Part).ApplyPoint(Local, Out);
}

static const char* TankDescriptor = R"({
  "articulations": [
    { "dis": 4096, "part": "turret" },
    { "cigi": 1, "part": "radar" },
    { "name": "radar_tilt", "part": "radar", "motion": "pitch", "max": 10 }
  ],
  "procedural": [
    { "part": "main_rotor", "type": "rotor", "rpm": 300, "when": "engine" },
    { "part": "wheel_fl", "type": "wheel", "radius": 0.5 },
    { "part": "wheel_fl", "type": "steer", "wheelbase": 3.0, "max": 30 }
  ],
  "curves": [
    { "name": "gear", "part": "radar", "motion": "z", "keys": [[0, 0], [8, 0.8]], "interpolation": "linear" }
  ],
  "attach_points": [ { "name": "mitragliatrice", "station": 1, "part": "turret", "position": [0, 0, 2.5] } ],
  "cables": [ { "name": "antenna", "from": { "part": "turret", "position": [2, 0, 2] }, "to": { "part": "root", "position": [-3, 0, 0] } } ],
  "thermal": { "futuro": true }
})";

struct FTank
{
	FModel Model;
	FModelDescriptor Desc;
	FModelRig Rig;
	FBoundDescriptor Bound;
	int32_t Turret = -1, Radar = -1, Rotor = -1, Wheel = -1;
};

static FTank MakeTank()
{
	FTank T;
	T.Model = BuildTank();
	std::string Error;
	ParseModelDescriptor(TankDescriptor, T.Desc, Error);
	FRigOptions Options;
	Options.KeepNodes = T.Desc.NamedParts();
	T.Rig = BuildRig(T.Model, Options);
	T.Bound = BindDescriptor(T.Desc, T.Rig);
	T.Turret = FindPartByName(T.Rig, "turret");
	T.Radar = FindPartByName(T.Rig, "radar");
	T.Rotor = FindPartByName(T.Rig, "main_rotor");
	T.Wheel = FindPartByName(T.Rig, "wheel_fl");
	return T;
}

// ===========================================================================

static void TestConventions()
{
	Section("1. Le convenzioni: DIS a destra, OpenFlight a sinistra");
	const FAffine Yaw = ActorRotation(90, 0, 0), Pitch = ActorRotation(0, 90, 0), Roll = ActorRotation(0, 0, 90);
	const double Forward[3] = { 1, 0, 0 }, Right[3] = { 0, 1, 0 };
	double A[3], B[3], C[3];
	Yaw.ApplyVector(Forward, A);
	Pitch.ApplyVector(Forward, B);
	Roll.ApplyVector(Right, C);
	Check(Near3(A, 0, 1, 0) && Near3(B, 0, 0, 1) && Near3(C, 0, 0, -1),
		"negli assi dell'attore: imbardata +90 porta l'avanti a DESTRA, beccheggio +90 in SU, rollio +90 l'ala destra GIU' (come DIS)");
	FPartPose Pose;
	Pose[EMotion::Yaw] = 30;
	Pose[EMotion::Pitch] = 5;
	Pose[EMotion::X] = 2;
	FDofValues Dof;
	PoseToDof(Pose, Dof);
	Check(Dof.Rotate[2] == -30 && Dof.Rotate[0] == 5 && Dof.Translate[1] == 2,
		"verso un DOF di OpenFlight: l'imbardata cambia segno (OpenFlight e' matematico), il beccheggio no, x avanti va sull'asse y del DOF");
	EMotion M;
	bool bRate = false;
	Check(DisMetricToMotion(11, M, bRate) && M == EMotion::Yaw && !bRate && DisMetricToMotion(14, M, bRate) && M == EMotion::Pitch && bRate
		&& !DisMetricToMotion(17, M, bRate), "le metriche di DIS: 11 azimut, 14 velocita' di elevazione; 17 non e' un asse");
}

static void TestDofAndKeptParts()
{
	Section("2. Il protocollo muove un DOF e un nodo qualsiasi");
	FTank T = MakeTank();
	Check(T.Turret > 0 && T.Rig.Parts[static_cast<size_t>(T.Turret)].Kind == EPartKind::Dof && T.Radar > 0
		&& T.Rig.Parts[static_cast<size_t>(T.Radar)].bArticulated && T.Rotor > 0 && T.Wheel > 0,
		"il rig tiene la torretta (DOF) e, perche' il descrittore li nomina, il radar, il rotore, la ruota");
	const FRigVertex* Tip = Foremost(T.Rig.Parts[static_cast<size_t>(T.Turret)]);
	const double TipLocal[3] = { Tip->P[0], Tip->P[1], Tip->P[2] };

	std::vector<FArticulationValue> Protocol;
	FArticulationValue Azimuth;
	Azimuth.Source = EArticulationSource::Dis;
	Azimuth.Id = 4096;
	Azimuth.Motion = EMotion::Yaw;
	Azimuth.Value = 30;
	Protocol.push_back(Azimuth);
	FDriveInputs In;
	In.Protocol = &Protocol;
	FRigDrive Drive;
	FRigState State = DefaultRigState(T.Rig);
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	double P[3];
	InRoot(T.Rig, State, T.Turret, TipLocal, P);
	Check(Near3(P, 3 * std::cos(30 * DegreesToRadians), 3 * std::sin(30 * DegreesToRadians), 2, 1e-6),
		"DIS torretta (4096) azimut +30: la punta della canna va a DESTRA (il DOF ha ricevuto -30, matematico)", Fmt("%.3f %.3f %.3f", P[0], P[1], P[2]));

	FArticulationValue Elevation = Azimuth;
	Elevation.Motion = EMotion::Pitch;
	Elevation.Value = 45;
	Protocol = { Elevation };
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	InRoot(T.Rig, State, T.Turret, TipLocal, P);
	Check(Near(State.Dofs[static_cast<size_t>(T.Turret)].Rotate[0], 20.0) && Near(P[2], 2 + 3 * std::sin(20 * DegreesToRadians), 1e-6),
		"elevazione 45: si ferma ai 20 gradi del limite del DOF, la canna sale", Fmt("z %.3f", P[2]));

	// Il radar (CIGI parte 1): imbardata 90 attorno al suo centro.
	const double Centre[3] = { -1, 1, 3 };
	const double Front[3] = { -0.5, 1, 3 };   // 0,5 m davanti al centro (file: (1, -0.5, 3))
	FArticulationValue Cigi;
	Cigi.Source = EArticulationSource::Cigi;
	Cigi.Id = 1;
	Cigi.Motion = EMotion::Yaw;
	Cigi.Value = 90;
	Protocol = { Cigi };
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	double C[3], F[3];
	InRoot(T.Rig, State, T.Radar, Centre, C);
	InRoot(T.Rig, State, T.Radar, Front, F);
	Check(Near3(C, -1, 1, 3) && Near3(F, -1, 1.5, 3),
		"CIGI parte 1, imbardata 90: il radar (non un DOF) gira attorno al suo centro, e il punto davanti va a destra",
		Fmt("%.3f %.3f %.3f", F[0], F[1], F[2]));

	// Un'articolazione per nome con il limite.
	FArticulationValue Tilt;
	Tilt.Source = EArticulationSource::Name;
	Tilt.Name = "radar_tilt";
	Tilt.Value = 30;
	SetCommanded(Drive, Tilt);
	Protocol.clear();
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	Check(Near(State.Extra[static_cast<size_t>(T.Radar)][EMotion::Pitch], 10.0), "un comando per nome (radar_tilt 30): il limite del descrittore lo ferma a 10");
	Drive.Commanded.clear();

	// Le velocita': 10 gradi al secondo per 2 s.
	FArticulationValue Rate = Azimuth;
	Rate.bRate = true;
	Rate.Value = 10;
	Protocol = { Rate };
	FRigDrive RateDrive;
	for (int Step = 0; Step <= 20; ++Step)
	{
		In.Time = Step * 0.1;
		DriveRig(T.Rig, T.Bound, In, RateDrive, State);
	}
	Check(Near(State.Dofs[static_cast<size_t>(T.Turret)].Rotate[2], -20.0, 1e-9), "una velocita' di azimut (10 gradi al secondo) integrata per 2 s: 20 gradi a destra");
}

static void TestProcedural()
{
	Section("3. Le regole procedurali: rotore, ruota, sterzo");
	FTank T = MakeTank();
	FRigDrive Drive;
	FRigState State = DefaultRigState(T.Rig);
	FDriveInputs In;
	In.bEngineOn = true;
	for (int Step = 0; Step <= 600; ++Step)
	{
		In.Time = Step * 0.05;
		DriveRig(T.Rig, T.Bound, In, Drive, State);
	}
	const double Before = State.Extra[static_cast<size_t>(T.Rotor)][EMotion::Yaw];
	In.Time += 0.05;
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	double Turn = State.Extra[static_cast<size_t>(T.Rotor)][EMotion::Yaw] - Before;
	if (Turn < 0) { Turn += 360; }
	Check(Near(Turn, 90.0, 0.5), "a regime (300 giri al minuto) il rotore fa 90 gradi in 0,05 s", Fmt("%.2f gradi", Turn));
	In.bEngineOn = false;
	for (int Step = 0; Step < 400; ++Step) { In.Time += 0.05; DriveRig(T.Rig, T.Bound, In, Drive, State); }
	Check(Drive.ProceduralRpm[0] < 1.0, "a motore spento rallenta fino a fermarsi (costante di tempo 3 s)", Fmt("%.3f giri", Drive.ProceduralRpm[0]));

	FRigDrive Wheels;
	FDriveInputs Move;
	Move.ForwardSpeed = 10;
	Move.Time = 0;
	DriveRig(T.Rig, T.Bound, Move, Wheels, State);
	Move.Time = 0.1;
	DriveRig(T.Rig, T.Bound, Move, Wheels, State);
	const double Spin = Wheels.ProceduralAngle[1];
	Check(Near(Spin, -10.0 / 0.5 * 0.1 * 57.29577951308232, 1e-6), "la ruota (raggio 0,5) a 10 m/s gira di 114,6 gradi in 0,1 s, col punto davanti che scende", Fmt("%.2f", Spin));
	Move.YawRateDeg = 10;
	Move.Time = 0.2;
	DriveRig(T.Rig, T.Bound, Move, Wheels, State);
	const double Steer = std::atan(3.0 * 10 * DegreesToRadians / 10) / DegreesToRadians;
	Check(Near(State.Extra[static_cast<size_t>(T.Wheel)][EMotion::Yaw], Steer, 1e-6), "lo sterzo: virando a destra (10 gradi al secondo a 10 m/s, passo 3 m) la ruota si gira di 3 gradi a destra",
		Fmt("%.3f gradi", Steer));
}

static void TestCurvesAndSequences()
{
	Section("4. Le curve e le sequenze");
	FTank T = MakeTank();
	FRigDrive Drive;
	FRigState State = DefaultRigState(T.Rig);
	FDriveInputs In;
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	Check(PlayCurve(T.Bound, Drive, "GEAR", false, 0.0) && !PlayCurve(T.Bound, Drive, "flaps", false, 0.0), "una curva per nome (maiuscole a parte); una che non c'e'");
	In.Time = 4;
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	const double Half = State.Extra[static_cast<size_t>(T.Radar)][EMotion::Z];
	In.Time = 10;
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	const double End = State.Extra[static_cast<size_t>(T.Radar)][EMotion::Z];
	PlayCurve(T.Bound, Drive, "gear", true, 10.0);
	In.Time = 12;
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	const double Back = State.Extra[static_cast<size_t>(T.Radar)][EMotion::Z];
	Check(Near(Half, 0.4) && Near(End, 0.8) && Near(Back, 0.6), "a meta' 0,4; finita resta a 0,8; all'indietro, 2 s dopo, 0,6", Fmt("%.3f %.3f %.3f", Half, End, Back));

	FScalarCurve Smooth;
	Smooth.Interpolation = ECurveInterpolation::Smooth;
	Smooth.Keys = { { 0, 0 }, { 1, 1 }, { 2, 3 } };
	Check(Near(Smooth.Sample(1.0), 1.0) && Near(Smooth.Sample(0.001), 0.0, 1e-4) && Smooth.Sample(0.5) > 0.0 && Smooth.Sample(1.5) > 1.0 && Smooth.Sample(1.5) < 3.0,
		"la curva morbida passa per le chiavi, parte ferma, cresce senza scalini");

	// Le sequenze: 4 fotogrammi, un giro in 1 s, l'ultimo dura 0,4 (gli altri 0,2).
	Check(SequenceFrame(4, 1.0, 0.4, 0, false, 0.1) == 0 && SequenceFrame(4, 1.0, 0.4, 0, false, 0.25) == 1 && SequenceFrame(4, 1.0, 0.4, 0, false, 0.45) == 2
		&& SequenceFrame(4, 1.0, 0.4, 0, false, 0.65) == 3 && SequenceFrame(4, 1.0, 0.4, 0, false, 0.99) == 3 && SequenceFrame(4, 1.0, 0.4, 0, false, 1.05) == 0,
		"i fotogrammi nel tempo, l'ultimo piu' lungo; poi si ricomincia");
	Check(SequenceFrame(4, 1.0, 0.0, 0, true, 1.1) == 3 && SequenceFrame(4, 1.0, 0.0, 0, true, 1.9) == 0 && SequenceFrame(4, 1.0, 0.0, 2, false, 2.5) == 3,
		"avanti e indietro (swing); due giri soli e poi resta sull'ultimo");
	In.Time = 0.75;
	FRigDrive Fresh;
	DriveRig(T.Rig, T.Bound, FDriveInputs{}, Fresh, State);
	DriveRig(T.Rig, T.Bound, In, Fresh, State);
	const int32_t Blink = T.Rig.FindSwitch("lampeggio");
	Check(Blink >= 0 && State.Masks[static_cast<size_t>(Blink)] == 1, "la sequenza del carro, dopo 0,75 s, mostra il secondo fotogramma");
}

static void TestCatenary()
{
	Section("5. La catenaria");
	const double Length = CatenaryLengthFromSag(300.0, 10.0);
	Check(Near(Length, 300.0 + 8.0 * 100.0 / (3.0 * 300.0), 0.01), "una campata di 300 m con 10 m di freccia e' lunga 300,89 m (la parabola lo dice quasi uguale)", Fmt("%.4f m", Length));
	const double A[3] = { 0, 0, 30 }, B[3] = { 300, 0, 30 };
	const auto Level = CatenaryPoints(A, B, Length, 100);
	Check(Near(Level[50][2], 20.0, 1e-6) && Near(Level[0][2], 30.0) && Near(Level[100][2], 30.0) && Near(Level[25][2], Level[75][2], 1e-9),
		"i punti: a meta' 10 m sotto, gli estremi esatti, simmetrica", Fmt("meta' %.6f", Level[50][2]));
	const double C[3] = { 0, 0, 0 }, D[3] = { 120, 160, 50 };
	const auto Slanted = CatenaryPoints(C, D, 230.0, 4000);
	double Arc = 0.0;
	for (size_t I = 1; I < Slanted.size(); ++I)
	{
		const double Dx = Slanted[I][0] - Slanted[I - 1][0], Dy = Slanted[I][1] - Slanted[I - 1][1], Dz = Slanted[I][2] - Slanted[I - 1][2];
		Arc += std::sqrt(Dx * Dx + Dy * Dy + Dz * Dz);
	}
	Check(Near(Arc, 230.0, 0.01) && Near(Slanted.back()[2], 50.0) && Near(Slanted[2000][0], 60.0, 1e-9),
		"con un dislivello di 50 m: la lunghezza misurata sui punti e' quella voluta (230 m), gli estremi giusti", Fmt("%.4f m", Arc));
	const auto Tight = CatenaryPoints(C, D, 10.0, 4);
	Check(Tight.size() == 5 && Near(Tight[2][2], 25.0), "un cavo piu' corto della distanza resta dritto (teso)");
}

static void TestAttachAndCables()
{
	Section("6. Punti di attacco e cavi seguono le parti");
	FTank T = MakeTank();
	FRigState State = DefaultRigState(T.Rig);
	const FAffine Rest = AttachPointToRoot(T.Rig, State, T.Bound, 0);
	FRigDrive Drive;
	FDriveInputs In;
	FArticulationValue Azimuth;
	Azimuth.Source = EArticulationSource::Dis;
	Azimuth.Id = 4096;
	Azimuth.Motion = EMotion::Yaw;
	Azimuth.Value = 90;
	std::vector<FArticulationValue> Protocol = { Azimuth };
	In.Protocol = &Protocol;
	const auto CableRest = CableToRoot(T.Rig, State, T.Bound, 0);
	DriveRig(T.Rig, T.Bound, In, Drive, State);
	const FAffine Turned = AttachPointToRoot(T.Rig, State, T.Bound, 0);
	const double Forward[3] = { 1, 0, 0 };
	double Dir[3];
	Turned.ApplyVector(Forward, Dir);
	Check(Near(Rest.T[2], 2.5) && Near(Turned.T[2], 2.5) && Near3(Dir, 0, 1, 0),
		"il punto di attacco sulla torretta resta a 2,5 m, e con la torretta girata di 90 guarda a destra");
	const auto Cable = CableToRoot(T.Rig, State, T.Bound, 0);
	Check(Cable.size() == 17 && Near(CableRest.front()[0], 2.0) && Near(Cable.front()[1], 2.0, 1e-6) && Near(Cable.back()[0], -3.0),
		"il cavo: l'estremo sulla torretta si sposta con lei (da 2 m avanti a 2 m a destra), l'altro resta");
}

static void TestDescriptor()
{
	Section("7. Il descrittore: letto, sbagliato, automatico");
	FModelDescriptor D;
	std::string Error;
	const bool bOk = ParseModelDescriptor(TankDescriptor, D, Error);
	Check(bOk && D.Articulations.size() == 3 && D.Articulations[0].bAnyMotion && D.Articulations[0].Id == 4096 && D.Procedural.size() == 3
		&& D.Curves.size() == 1 && D.AttachPoints.size() == 1 && D.Cables.size() == 1 && D.Warnings.empty() && D.Raw["thermal"].IsObject(),
		"il descrittore del carro: tre articolazioni, tre regole, una curva, un attacco, un cavo; la sezione dei pezzi dopo resta da parte", Error);
	FModelDescriptor Precise;
	ParseModelDescriptor(R"({"articulations":[{"dis":4429,"part":"gun"}]})", Precise, Error);
	Check(Precise.Articulations.size() == 1 && Precise.Articulations[0].Id == 4416 && !Precise.Articulations[0].bAnyMotion
		&& Precise.Articulations[0].Motion == EMotion::Pitch, "un parametro preciso (4429 = cannone 4416 + elevazione 13)");
	FModelDescriptor Bad;
	const bool bParsed = ParseModelDescriptor(R"({"articulations":[{"dis":4096},{"cigi":2,"part":"x","motion":"spin"}],"cosa":1})", Bad, Error);
	Check(bParsed && Bad.Articulations.empty() && Bad.Warnings.size() == 3, "le voci sbagliate: avvisi (senza parte, asse sconosciuto, chiave sconosciuta), non errori",
		Bad.Warnings.empty() ? std::string() : Bad.Warnings[0] + " / " + Bad.Warnings[1]);
	FModelDescriptor Broken;
	Check(!ParseModelDescriptor("{\"articulations\": [", Broken, Error) && Error.find("riga") != std::string::npos, "un JSON rotto e' un errore, con la riga", Error);

	FTank T = MakeTank();
	FModelDescriptor Missing;
	ParseModelDescriptor(R"({"procedural":[{"part":"elica","type":"propeller"}]})", Missing, Error);
	FModelRig Rig = BuildRig(T.Model);
	const FBoundDescriptor Bound = BindDescriptor(Missing, Rig);
	Check(Bound.ProceduralPart[0] == -1 && Bound.Warnings.size() == 1 && Bound.Warnings[0].find("turret") != std::string::npos,
		"una parte che il modello non ha: un avviso che elenca quelle che ci sono", Bound.Warnings.empty() ? std::string() : Bound.Warnings[0]);

	const FModelDescriptor Auto = AutoDescriptor(T.Model);
	bool bRotor = false, bWheel = false, bTurret = false;
	for (const FDescProcedural& P : Auto.Procedural)
	{
		bRotor = bRotor || (P.Part == "main_rotor" && P.Type == EProceduralType::Rotor && P.When == EProceduralWhen::Engine);
		bWheel = bWheel || (P.Part == "wheel_fl" && P.Type == EProceduralType::Wheel && Near(P.Radius, 0.5));
	}
	for (const FDescArticulation& A : Auto.Articulations) { bTurret = bTurret || (A.Part == "turret" && A.Id == 4096); }
	Check(Auto.bAutomatic && bRotor && bWheel && bTurret, "senza descrittore, dai nomi: il rotore gira a motore acceso, la ruota (1 m: raggio 0,5) rotola, la torretta risponde a DIS 4096");
}

static void TestRegistry()
{
	Section("8. Il registro: articolazioni a pezzi o complete, l'aggancio");
	using namespace GeoWorld::Entities;
	FEntityRegistry Registry;
	FEntityUpdate U;
	U.Key = FEntityKey{ 1, 7 };
	U.State.Position = GeoWorld::Core::FEcef{ 6378137.0, 0.0, 0.0 };
	U.State.Time = 1.0;
	U.ReceivedSeconds = 1.0;
	FArticulationValue A;
	A.Source = EArticulationSource::Cigi;
	A.Id = 1;
	A.Motion = EMotion::Yaw;
	A.Value = 10;
	U.Articulations = { A };
	Registry.Apply(U);
	FEntityUpdate Partial;
	Partial.Key = U.Key;
	Partial.bHasState = false;
	FArticulationValue B = A;
	B.Motion = EMotion::Pitch;
	B.Value = 5;
	FArticulationValue A2 = A;
	A2.Value = 20;
	Partial.Articulations = { B, A2 };
	Partial.bHasAppearance = true;
	Partial.Appearance.Damage = 2;
	Check(Registry.Apply(Partial) == EApplyResult::Updated && Registry.Find(U.Key)->Articulations.size() == 2
		&& Registry.Find(U.Key)->Articulations[0].Value == 20 && Registry.Find(U.Key)->Appearance.Damage == 2,
		"un messaggio senza stato (CIGI, a pezzi): le articolazioni si aggiornano una a una, l'aspetto pure");
	FEntityUpdate Complete = U;
	Complete.State.Time = 2.0;
	Complete.ReceivedSeconds = 2.0;
	Complete.bArticulationsComplete = true;
	Complete.Articulations = { B };
	Registry.Apply(Complete);
	Check(Registry.Find(U.Key)->Articulations.size() == 1, "un messaggio completo (DIS) le sostituisce tutte");
	FEntityUpdate Stranger = Partial;
	Stranger.Key = FEntityKey{ 1, 99 };
	Check(Registry.Apply(Stranger) == EApplyResult::Ignored && Registry.Num() == 1, "le articolazioni di un'entita' che non si conosce si ignorano");

	// L'aggancio: la madre a (R, 0, 0) con il corpo girato; la figlia 10 m avanti, girata di 90 gradi a destra.
	const FQuatD ParentAttitude = FQuatD::FromAxisAngle(GeoWorld::Core::FEcef{ 0, 0, 1 }, 0.7);
	FEntityUpdate Parent = U;
	Parent.Key = FEntityKey{ 1, 10 };
	Parent.State.Orientation = ParentAttitude;
	Parent.Articulations.clear();
	Registry.Apply(Parent);
	FEntityUpdate Child = Parent;
	Child.Key = FEntityKey{ 1, 11 };
	Child.bHasAttach = true;
	Child.Attach.bAttached = true;
	Child.Attach.Parent = Parent.Key;
	Child.Attach.Offset = GeoWorld::Core::FEcef{ 10, 0, 0 };
	Child.Attach.Relative.Yaw = 90 * DegreesToRadians;
	Registry.Apply(Child);
	const FDrawnPose Pose = Registry.PoseAt(*Registry.Find(Child.Key), 2.5);
	const GeoWorld::Core::FEcef Expected = Parent.State.Position + ParentAttitude.Rotate(GeoWorld::Core::FEcef{ 10, 0, 0 });
	const GeoWorld::Core::FEcef ChildForward = Pose.Orientation.Rotate(GeoWorld::Core::FEcef{ 1, 0, 0 });
	const GeoWorld::Core::FEcef ParentRight = ParentAttitude.Rotate(GeoWorld::Core::FEcef{ 0, 1, 0 });
	Check((Pose.Position - Expected).Length() < 1e-6 && (ChildForward - ParentRight).Length() < 1e-9,
		"la figlia agganciata sta 10 m davanti alla madre (nei suoi assi) e guarda alla sua destra", Fmt("%.2e m", (Pose.Position - Expected).Length()));
}

struct FVec3 { double X = 0.0, Y = 0.0, Z = 0.0; };

/** Un punto della radice nel sistema della parte a riposo, e dove sta adesso nella radice. */
static FVec3 FollowPoint(const FModelRig& Rig, const FRigState& State, int32_t Part, const double Root[3])
{
	double Local[3], Now[3];
	PartToRoot(Rig, DefaultRigState(Rig), Part).Inverse().ApplyPoint(Root, Local);
	PartToRoot(Rig, State, Part).ApplyPoint(Local, Now);
	return FVec3{ Now[0], Now[1], Now[2] };
}

static void TestExampleDescriptor(const char* GlbPath, const char* JsonPath)
{
	Section("Il descrittore d'esempio sul carro di Blender");
	if (!GlbPath || !JsonPath)
	{
		std::printf("  (saltato: geoarticulation_tests <blender_tank.glb> <blender_tank.geoworld.json>)\n");
		return;
	}
	FFileAccess Files;
	Files.Read = [](const std::string& Path, std::vector<uint8_t>& Out)
	{
		std::ifstream In(Path, std::ios::binary);
		if (!In) { return false; }
		Out.assign(std::istreambuf_iterator<char>(In), std::istreambuf_iterator<char>());
		return true;
	};
	Files.Exists = [](const std::string& Path) { return static_cast<bool>(std::ifstream(Path)); };
	const std::function<bool(const std::string&, std::vector<uint8_t>&)> ReadFile = Files.Read;
	std::vector<uint8_t> Text;
	FModelDescriptor Desc;
	std::string Error;
	const bool bParsed = ReadFile(JsonPath, Text) && ParseModelDescriptor(std::string(Text.begin(), Text.end()), Desc, Error);
	Check(bParsed && Desc.Warnings.empty(), "il descrittore d'esempio si legge senza avvisi", Error);
	FModel Model;
	const bool bLoaded = LoadModelFile(GlbPath, Files, Model, Error);
	Check(bLoaded, "il carro di Blender si legge", Error);
	if (!bParsed || !bLoaded) { return; }

	FThermalModel Thermal;
	const bool bThermal = ParseThermalSection(Desc.Raw["thermal"], Thermal);
	Check(bThermal && Thermal.Zones.size() == 4 && Thermal.Links.size() == 3 && Thermal.Warnings.empty(), "la sua sezione 'thermal' si legge: 4 zone, 3 collegamenti");
	FRigOptions Options;
	Options.KeepNodes = Desc.NamedParts();
	for (const std::string& Name : ThermalKeepNodes(Model, &Thermal)) { Options.KeepNodes.push_back(Name); }
	FModelRig Rig = BuildRig(Model, Options);
	const FBoundDescriptor Bound = BindDescriptor(Desc, Rig);
	const std::vector<int32_t> Zones = PartZones(Rig, Thermal);
	Check(Zones.size() == Rig.Parts.size() && Zones[static_cast<size_t>(FindPartByName(Rig, "torretta"))] == Thermal.FindZone("scafo")
		&& Zones[static_cast<size_t>(FindPartByName(Rig, "canna"))] == Thermal.FindZone("canna"), "la torretta e' nello scafo, la canna nella sua zona");
	bool bAllParts = true;
	for (const int32_t Part : Bound.ArticulationPart) { bAllParts = bAllParts && Part >= 0; }
	Check(Bound.Warnings.empty() && bAllParts && Bound.AttachPart[0] >= 0, "si aggancia al rig: ogni voce trova la sua parte",
		Bound.Warnings.empty() ? std::string() : Bound.Warnings[0]);
	const int32_t Gun = FindPartByName(Rig, "canna");
	FCollisionModel Collision;
	const bool bCollision = ParseCollisionSection(Desc.Raw["collision"], Rig, Collision);
	Check(bCollision && std::fabs(Collision.MassKg - 42000.0) < 1e-9 && Collision.Shapes.size() == 3,
		"la sezione 'collision': la massa, e senza forme le scatole delle tre parti");
	FDamageModel Damage;
	const bool bDamage = ParseDamageSection(Desc.Raw["damage"], Rig, Damage);
	Check(bDamage && Damage.Warnings.empty() && Damage.Detach.size() == 1 && Damage.Detach[0] == FindPartByName(Rig, "torretta")
		&& Damage.SmokePoints.size() == 1 && Damage.Switch < 0 && std::fabs(Damage.BurnMinutes - 8.0) < 1e-12,
		"la sezione 'damage': la torretta vola via, fumo e fuoco dal retro, nessuno switch (il carro si annerisce)");

	// Torretta a 90 gradi a destra e canna su di 10: la volata (5, 0, 1.9) gira attorno al perno della torretta
	// (0, 0, 1.9) e si alza attorno al perno della canna (1, 0, 1.9, scritto nel descrittore).
	std::vector<FArticulationValue> Protocol(2);
	Protocol[0].Source = EArticulationSource::Dis; Protocol[0].Id = 4096; Protocol[0].Motion = EMotion::Yaw; Protocol[0].Value = 90.0;
	Protocol[1].Source = EArticulationSource::Dis; Protocol[1].Id = 4416; Protocol[1].Motion = EMotion::Pitch; Protocol[1].Value = 10.0;
	FDriveInputs In;
	In.Time = 1.0;
	In.Protocol = &Protocol;
	FRigDrive Drive;
	FRigState State = DefaultRigState(Rig);
	DriveRig(Rig, Bound, In, Drive, State);
	const double Muzzle[3] = { 5.0, 0.0, 1.9 };
	const double Up = 4.0 * std::sin(10.0 * DegreesToRadians), Along = 4.0 * std::cos(10.0 * DegreesToRadians);
	const FVec3 Tip = FollowPoint(Rig, State, Gun, Muzzle);
	Check(std::fabs(Tip.X) < 1e-6 && std::fabs(Tip.Y - (1.0 + Along)) < 1e-6 && std::fabs(Tip.Z - (1.9 + Up)) < 1e-6,
		"DIS 4096 a 90 e 4416 a 10: la volata guarda a destra, alzata di 10 gradi attorno agli orecchioni", Fmt("%.3f %.3f %.3f", Tip.X, Tip.Y, Tip.Z));

	const FAffine Station = AttachPointToRoot(Rig, State, Bound, 0);
	Check(std::fabs(Station.T[0] + 0.55) < 1e-6 && std::fabs(Station.T[1] - 0.2) < 1e-6 && std::fabs(Station.T[2] - 2.3) < 1e-6,
		"la stazione 1 (sulla torretta) gira con la torretta", Fmt("%.3f %.3f %.3f", Station.T[0], Station.T[1], Station.T[2]));
	const std::vector<std::array<double, 3>> Cable = CableToRoot(Rig, State, Bound, 0);
	Check(Cable.size() == 13 && std::fabs(Cable.front()[0] + 0.6) < 1e-6 && std::fabs(Cable.front()[1] + 0.9) < 1e-6
		&& std::fabs(Cable.back()[0] + 2.9) < 1e-6 && std::fabs(Cable.back()[1] - 0.9) < 1e-6,
		"il cavo dell'antenna parte dalla torretta (che ha girato) e arriva allo scafo (fermo)",
		Fmt("%.3f %.3f -> %.3f %.3f", Cable.front()[0], Cable.front()[1], Cable.back()[0], Cable.back()[1]));

	// La canna oltre il limite del descrittore (20 gradi): si ferma li'.
	Protocol[0].Value = 0.0;
	Protocol[1].Value = 35.0;
	In.Time = 2.0;
	DriveRig(Rig, Bound, In, Drive, State);
	const FVec3 High = FollowPoint(Rig, State, Gun, Muzzle);
	Check(std::fabs(High.Z - (1.9 + 4.0 * std::sin(20.0 * DegreesToRadians))) < 1e-6, "la canna si ferma al limite del descrittore (20 gradi)",
		Fmt("alto %.3f m", High.Z));

	// Il rinculo: la curva porta la canna indietro di 45 cm in 0.06 s.
	FRigDrive Recoil;
	FRigState Rest = DefaultRigState(Rig);
	FDriveInputs Still;
	Still.Time = 10.0;
	DriveRig(Rig, Bound, Still, Recoil, Rest);
	Check(PlayCurve(Bound, Recoil, "rinculo", false, 10.0), "la curva 'rinculo' parte");
	Still.Time = 10.06;
	DriveRig(Rig, Bound, Still, Recoil, Rest);
	const FVec3 Back = FollowPoint(Rig, Rest, Gun, Muzzle);
	Check(std::fabs(Back.X - 4.55) < 1e-6 && std::fabs(Back.Z - 1.9) < 1e-6, "al colmo del rinculo la volata e' 45 cm piu' indietro", Fmt("%.3f", Back.X));
}

int main(int ArgCount, char** Arguments)
{
	std::printf("=====================================================\n");
	std::printf(" GeoModels -- le articolazioni (M3)\n");
	std::printf("=====================================================\n");
	TestConventions();
	TestDofAndKeptParts();
	TestProcedural();
	TestCurvesAndSequences();
	TestCatenary();
	TestAttachAndCables();
	TestDescriptor();
	TestRegistry();
	TestExampleDescriptor(ArgCount > 2 ? Arguments[1] : nullptr, ArgCount > 2 ? Arguments[2] : nullptr);
	std::printf("\n=====================================================\n");
	std::printf(" RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	std::printf("=====================================================\n");
	return GFailed == 0 ? 0 : 1;
}
