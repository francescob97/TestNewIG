// =============================================================================
//  Test di HLA (Hla/HlaEncoding.h, Hla/RprFom.h), senza Unreal e senza RTI.
//
//  Per DIS c'era open-dis; per la codifica di HLA non c'e' un'altra
//  implementazione a portata: qui i byte sono scritti a mano dalla norma
//  (IEEE 1516.2, l'RPR-FOM 2.0), allineamenti compresi. La prova con un RTI
//  vero manca (docs/hla-verifica.md).
// =============================================================================
#include "Hla/HlaEncoding.h"
#include "Hla/RprFom.h"
#include "Entities/EntityRegistry.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace GeoWorld;
using namespace GeoWorld::Hla;
using GeoWorld::Core::FEcef;
using GeoWorld::Core::FGeodetic;
using GeoWorld::Entities::FQuatD;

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

static bool Near(double A, double B, double Tolerance) { return std::fabs(A - B) <= Tolerance; }

static void PutF64(std::vector<uint8_t>& Out, double V)
{
	uint64_t Bits;
	std::memcpy(&Bits, &V, 8);
	for (int I = 7; I >= 0; --I) { Out.push_back(static_cast<uint8_t>(Bits >> (8 * I))); }
}

static void PutF32(std::vector<uint8_t>& Out, float V)
{
	uint32_t Bits;
	std::memcpy(&Bits, &V, 4);
	for (int I = 3; I >= 0; --I) { Out.push_back(static_cast<uint8_t>(Bits >> (8 * I))); }
}

static void PutU32(std::vector<uint8_t>& Out, uint32_t V)
{
	for (int I = 3; I >= 0; --I) { Out.push_back(static_cast<uint8_t>(V >> (8 * I))); }
}

static std::string Hex(const std::vector<uint8_t>& Bytes, size_t From, size_t Count)
{
	std::string Out;
	char Buffer[4];
	for (size_t I = From; I < From + Count && I < Bytes.size(); ++I) { std::snprintf(Buffer, sizeof(Buffer), "%02x", Bytes[I]); Out += Buffer; }
	return Out;
}

static Entities::FEntityKind Kind(uint8_t K, uint8_t Domain, uint16_t Country, uint8_t Category, uint8_t Sub = 0)
{
	Entities::FEntityKind T;
	T.Kind = K; T.Domain = Domain; T.Country = Country; T.Category = Category; T.Subcategory = Sub;
	return T;
}

static std::vector<uint8_t> TypeBytes(const Entities::FEntityKind& K)
{
	std::vector<uint8_t> Bytes;
	FEncoder E(Bytes);
	EncodeEntityType(E, K);
	return Bytes;
}

static std::vector<uint8_t> Name(const std::string& Text)
{
	std::vector<uint8_t> Bytes;
	FEncoder E(Bytes);
	E.UnicodeString(Text);
	return Bytes;
}

// =============================================================================

static void TestEncoding()
{
	Section("La codifica di base: big-endian e allineamenti");
	std::vector<uint8_t> Bytes;
	FEncoder E(Bytes);
	E.Octet(7);
	E.F64(1.0);   // un double dopo un ottetto: sette byte di imbottitura
	E.Octet(1);
	E.F32(2.0f);  // un float dopo un ottetto: tre byte
	E.U16(0x1234);
	Check(Bytes.size() == 26 && Hex(Bytes, 0, 16) == "07000000000000003ff0000000000000" && Hex(Bytes, 16, 10) == "01000000400000001234",
		"un ottetto, poi un double all'offset 8; un ottetto, poi un float all'offset 20, poi 16 bit al 24", Hex(Bytes, 0, Bytes.size()));
	FDecoder D(Bytes.data(), Bytes.size());
	const uint8_t A = D.Octet();
	const double B = D.F64();
	const uint8_t C = D.Octet();
	const float F = D.F32();
	Check(A == 7 && B == 1.0 && C == 1 && F == 2.0f && D.U16() == 0x1234 && D.Ok(), "e riletti, con gli stessi salti");
	const uint16_t Missing = D.U16();
	Check(!D.Ok() && Missing == 0, "leggere oltre la fine: l'errore resta (Ok() falso), e torna zero");
	std::vector<uint8_t> Text = Name("Tank-1 è");
	FDecoder T(Text.data(), Text.size());
	Check(Hex(Text, 0, 8) == "0000000800540061" && T.UnicodeString() == "Tank-1 è" && T.Ok(),
		"HLAunicodeString: il numero dei caratteri (32 bit) e poi UTF-16 big-endian; l'accento va e torna");
}

static void TestSpatial()
{
	Section("Spatial, il record variante");
	// FPW scritto a mano: 02 | 7 zeri | 3 double | 00 | 3 zeri | 3 float (assetto) | 3 float (velocita') = 60 byte.
	std::vector<uint8_t> Hand = { 2, 0, 0, 0, 0, 0, 0, 0 };
	PutF64(Hand, 4472000.25); PutF64(Hand, 601000.5); PutF64(Hand, 4492000.75);
	Hand.push_back(0); Hand.push_back(0); Hand.push_back(0); Hand.push_back(0);
	PutF32(Hand, 0.5f); PutF32(Hand, -0.25f); PutF32(Hand, 1.75f);
	PutF32(Hand, 10.0f); PutF32(Hand, -20.0f); PutF32(Hand, 30.0f);
	FSpatial S;
	const bool bRead = DecodeSpatial(Hand, S);
	Check(Hand.size() == 60 && bRead && S.Algorithm == 2 && S.Location[1] == 601000.5 && !S.bFrozen && S.Orientation[2] == 1.75f && S.Velocity[1] == -20.0f,
		"FPW scritto a mano (60 byte): il discriminante, 7 di imbottitura, la posizione, IsFrozen, 3 di imbottitura, l'assetto, la velocita'");
	Check(EncodeSpatial(S) == Hand, "e riscritto: gli stessi byte");
	const auto SizeOf = [](uint8_t Algorithm) { FSpatial X; X.Algorithm = Algorithm; return static_cast<double>(EncodeSpatial(X).size()); };
	Check(SizeOf(1) == 48 && SizeOf(2) == 60 && SizeOf(3) == 72 && SizeOf(4) == 84 && SizeOf(5) == 72 && SizeOf(8) == 84 && SizeOf(0) == 48,
		"le misure delle alternative: fermo 48, FP 60, RP 72, RV 84, FV 72 (e i B come i W)",
		Fmt("%.0f %.0f %.0f %.0f", SizeOf(1), SizeOf(2), SizeOf(3), SizeOf(4)));
	FSpatial Rv;
	Rv.Algorithm = 8;
	Rv.bFrozen = true;
	Rv.Acceleration[2] = 9.5f;
	Rv.AngularVelocity[0] = 0.125f;
	const std::vector<uint8_t> RvBytes = EncodeSpatial(Rv);
	FSpatial Back;
	Check(DecodeSpatial(RvBytes, Back) && Back.bFrozen && Back.Acceleration[2] == 9.5f && Back.AngularVelocity[0] == 0.125f && RvBytes[32] == 1,
		"RVB: accelerazione e velocita' angolari dopo la velocita'; IsFrozen al byte 32");
	std::vector<uint8_t> Short(Hand.begin(), Hand.begin() + 50);
	Check(!DecodeSpatial(Short, Back), "troncato: rifiutato");
}

static void TestRecords()
{
	Section("Gli altri attributi");
	// Due parametri articolati scritti a mano: 4 + 20 + 20 byte.
	std::vector<uint8_t> Hand;
	PutU32(Hand, 2);
	Hand.insert(Hand.end(), { 0, 0, 0, 0 });            // cambi, imbottitura, attaccata a
	PutU32(Hand, 0); PutU32(Hand, 4096); PutU32(Hand, 11); PutF32(Hand, 0.5f);
	Hand.insert(Hand.end(), { 0, 0, 0, 0 });
	PutU32(Hand, 1); PutU32(Hand, 1);
	Hand.insert(Hand.end(), { 2, 1, 0, 105, 1, 2, 0, 0 });
	std::vector<FArticulatedParameter> List;
	const bool bList = DecodeArticulatedParameters(Hand, List);
	Check(Hand.size() == 44 && bList && List.size() == 2 && List[0].Class == 4096 && List[0].Metric == 11 && List[0].Value == 0.5f && List[1].Type == 1
		&& List[1].Station == 1 && List[1].Store == Kind(2, 1, 105, 1, 2), "ArticulatedParametersArray a mano: il numero, poi venti byte per parametro (classe e metrica separate)");
	Check(EncodeArticulatedParameters(List) == Hand, "e riscritto uguale");
	std::vector<Models::FArticulationValue> Parts;
	std::vector<Entities::FAttachedStore> Stores;
	PartsFromParameters(List, Parts, Stores);
	Check(Parts.size() == 1 && Parts[0].Id == 4096 && Parts[0].Motion == Models::EMotion::Yaw && Near(Parts[0].Value, 28.6479, 1e-3) && Stores.size() == 1
		&& Stores[0].Station == 1, "per il rig: la torretta (0,5 rad = 28,65 gradi) e il carico sulla stazione 1, come da DIS");
	std::string Marking;
	const std::vector<uint8_t> MarkingBytes = EncodeMarking("ALFA-1");
	Check(MarkingBytes.size() == 12 && MarkingBytes[0] == 1 && MarkingBytes[1] == 'A' && DecodeMarking(MarkingBytes, Marking) && Marking == "ALFA-1",
		"Marking: la codifica (1 ASCII) e 11 ottetti");
	bool Flag = false;
	const bool bOne = DecodeBoolean({ 1 }, Flag) && Flag;
	const bool bFour = DecodeBoolean({ 0, 0, 0, 1 }, Flag) && Flag;
	const bool bZero = DecodeBoolean({ 0 }, Flag) && !Flag;
	uint32_t Damage = 0;
	Check(bOne && bFour && bZero && !DecodeBoolean({}, Flag) && DecodeEnum32({ 0, 0, 0, 2 }, Damage) && Damage == 2,
		"i booleani (un ottetto, o un intero piu' lungo), DamageState a 32 bit");
	Dis::FEntityId Id;
	Check(DecodeEntityIdentifier({ 0, 1, 0x0B, 0xB9, 0, 7 }, Id) && Id == Dis::FEntityId{ 1, 3001, 7 } && TypeBytes(Kind(1, 2, 225, 1)) == std::vector<uint8_t>{ 1, 2, 0, 225, 1, 0, 0, 0 },
		"EntityIdentifier e EntityType: gli stessi byte di DIS");
}

// =============================================================================

static FValues Aircraft(uint8_t Algorithm, const FQuatD& Orientation, const FEcef& Position, const FEcef& Velocity, const FEcef& Rates)
{
	FValues V;
	V[Rpr::EntityType] = TypeBytes(Kind(1, 2, 105, 1));
	FSpatial S;
	S.Algorithm = Algorithm;
	S.Location[0] = Position.X; S.Location[1] = Position.Y; S.Location[2] = Position.Z;
	const Entities::FEuler Angles = Entities::DisEulerFromOrientation(Orientation);
	S.Orientation[0] = static_cast<float>(Angles.Yaw); S.Orientation[1] = static_cast<float>(Angles.Pitch); S.Orientation[2] = static_cast<float>(Angles.Roll);
	S.Velocity[0] = static_cast<float>(Velocity.X); S.Velocity[1] = static_cast<float>(Velocity.Y); S.Velocity[2] = static_cast<float>(Velocity.Z);
	S.AngularVelocity[0] = static_cast<float>(Rates.X); S.AngularVelocity[1] = static_cast<float>(Rates.Y); S.AngularVelocity[2] = static_cast<float>(Rates.Z);
	V[Rpr::Spatial] = EncodeSpatial(S);
	V[Rpr::Marking] = EncodeMarking("FALCO");
	V[Rpr::ForceIdentifier] = { 1 };
	V[Rpr::PowerPlantOn] = { 1 };
	V[Rpr::NavigationLightsOn] = { 1 };
	return V;
}

static void TestTranslator()
{
	Section("Il traduttore: oggetti e attributi a pezzi");
	FRprTranslator::FSettings Settings;
	Settings.SourceId = 6;
	FRprTranslator T(Settings);
	FRprTranslator::FOutput Out;
	T.Discover(101, "Aereo_A", 0.0);
	FValues OnlyType;
	OnlyType[Rpr::EntityType] = TypeBytes(Kind(1, 2, 105, 1));
	T.Reflect(101, OnlyType, 0.1, Out);
	const bool bWaits = Out.Updates.empty() && T.Stats().WithoutSpatial == 1;
	const FQuatD Level = Entities::OrientationFromLocalEuler(45.0 * Core::DegToRad, 7.0 * Core::DegToRad, Entities::FEuler{});
	const FEcef Position = Core::GeodeticToEcef(FGeodetic::FromDegrees(45.0, 7.0, 2000.0), Core::WGS84);
	const FEcef Velocity = Level.Rotate(FEcef{ 100.0, 0.0, 0.0 });
	T.Reflect(101, Aircraft(8, Level, Position, Velocity, FEcef{ 0.0, 0.0, 0.1 }), 0.2, Out);
	const FEntityUpdate* U = Out.Updates.empty() ? nullptr : &Out.Updates[0];
	const FEcef Turn = U ? Level.Conjugate().Rotate(U->State.Acceleration) : FEcef{};
	Check(bWaits && U && U->bHasState && U->Key == T.KeyOf(101) && U->Label == "FALCO" && U->Force == Entities::EForce::Friendly && U->Kind == Kind(1, 2, 105, 1)
		&& U->Algorithm == Entities::EDeadReckoning::RVB && (U->State.Position - Position).Length() < 1e-6 && (U->State.Orientation.Conjugate() * Level).AngleRad() < 1e-6
		&& Near(Turn.Y, 10.0, 1e-3) && U->Appearance.bEngineOn && U->Appearance.bNavLights && !U->bClampToGround && U->State.Time == 0.2,
		"senza Spatial si aspetta; poi l'aereo: il nome, la fazione, RVB con l'accelerazione nel corpo riportata nel mondo (la centripeta), le luci, il tempo d'arrivo");
	Out = FRprTranslator::FOutput{};
	FValues Damage;
	Damage[Rpr::DamageState] = { 0, 0, 0, 3 };
	Damage[Rpr::FlamesPresent] = { 1 };
	Damage[Rpr::SmokePlumePresent] = { 1 };
	T.Reflect(101, Damage, 0.5, Out);
	Check(Out.Updates.size() == 1 && !Out.Updates[0].bHasState && Out.Updates[0].bHasAppearance && Out.Updates[0].Appearance.Damage == 3
		&& Out.Updates[0].Appearance.bFlames && Out.Updates[0].Appearance.bSmoke && Out.Updates[0].Appearance.bNavLights, "solo il danno: un aggiornamento senza stato, con l'aspetto (le luci di prima restano)");
	Out = FRprTranslator::FOutput{};
	FValues Moved;
	FSpatial Frozen;
	Frozen.Algorithm = 2;
	Frozen.bFrozen = true;
	Frozen.Location[0] = 6378137.0;
	Moved[Rpr::Spatial] = EncodeSpatial(Frozen);
	T.Reflect(101, Moved, 0.6, Out);
	Check(Out.Updates.size() == 1 && Out.Updates[0].bHasState && Out.Updates[0].State.Position.X == 6378137.0 && Out.Updates[0].Algorithm == Entities::EDeadReckoning::Static
		&& Out.Updates[0].Appearance.bFrozen && Out.Updates[0].Label == "FALCO", "solo Spatial, ferma (IsFrozen): lo stato, algoritmo fermo, e il nome di prima");

	Entities::FEntityRegistry Registry;
	for (const FEntityUpdate& Each : Out.Updates) { Registry.Apply(Each); }

	Section("Il traduttore: chi se ne va, il battito, la terra");
	Out = FRprTranslator::FOutput{};
	T.Tick(1.7, Out);
	const bool bBeat = Out.Updates.size() == 1 && !Out.Updates[0].bHasState;
	Out = FRprTranslator::FOutput{};
	T.Remove(101, 2.0, Out);
	Check(bBeat && Out.Updates.size() == 1 && Out.Updates[0].bRemove && T.Objects() == 0, "il battito vuoto al secondo; removeObjectInstance la toglie");
	T.Discover(102, "Carro_B", 3.0);
	FValues Tank;
	Tank[Rpr::EntityType] = TypeBytes(Kind(1, 1, 105, 1));
	FSpatial Ground;
	Ground.Algorithm = 1;
	Tank[Rpr::Spatial] = EncodeSpatial(Ground);
	Out = FRprTranslator::FOutput{};
	T.Reflect(102, Tank, 3.0, Out);
	const bool bClamped = !Out.Updates.empty() && Out.Updates[0].bClampToGround && Out.Updates[0].Label == "Carro_B";
	Out = FRprTranslator::FOutput{};
	T.Tick(40.0, Out);
	Check(bClamped && Out.Updates.size() == 1 && Out.Updates[0].bRemove && T.Stats().TimedOut == 1,
		"un carro senza Marking prende il nome dell'oggetto e si appoggia; un federato caduto: dopo 30 s di silenzio i suoi oggetti se ne vanno");
	Out = FRprTranslator::FOutput{};
	T.Discover(103, "Rotto", 41.0);
	FValues Bad;
	Bad[Rpr::Spatial] = { 1, 2, 3 };
	Bad[Rpr::EntityType] = TypeBytes(Kind(1, 1, 105, 1));
	T.Reflect(103, Bad, 41.0, Out);
	T.Reflect(103, Bad, 41.1, Out);
	Check(Out.Updates.empty() && T.Stats().BadValues == 2 && Out.Notes.size() == 1, "Spatial illeggibile: contato, detto una volta, niente entita'");

	Section("Le interazioni");
	FRprTranslator I(Settings);
	FRprTranslator::FOutput Events;
	I.Discover(201, "Carro_A", 0.0);
	FValues Fire;
	Fire[Rpr::FiringObjectIdentifier] = Name("Carro_A");
	Fire[Rpr::TargetObjectIdentifier] = Name("Sconosciuto");
	std::vector<uint8_t> Where;
	FEncoder WhereEncoder(Where);
	WhereEncoder.F64(4472010.0); WhereEncoder.F64(601010.0); WhereEncoder.F64(4492010.0);
	Fire[Rpr::FiringLocation] = Where;
	std::vector<uint8_t> Speed;
	FEncoder SpeedEncoder(Speed);
	SpeedEncoder.F32(800.0f); SpeedEncoder.F32(0.0f); SpeedEncoder.F32(10.0f);
	Fire[Rpr::InitialVelocityVector] = Speed;
	Fire[Rpr::MunitionType] = TypeBytes(Kind(2, 9, 105, 2, 1));
	std::vector<uint8_t> Range;
	FEncoder RangeEncoder(Range);
	RangeEncoder.F32(2500.0f);
	Fire[Rpr::FireControlSolutionRange] = Range;
	I.Interaction(Rpr::WeaponFire, Fire, 1.0, Events);
	FValues Boom;
	Boom[Rpr::FiringObjectIdentifier] = Name("Carro_A");
	Boom[Rpr::DetonationLocation] = Where;
	Boom[Rpr::DetonationResultCode] = { 3 };
	I.Interaction(Rpr::MunitionDetonation, Boom, 4.0, Events);
	I.Interaction("HLAinteractionRoot.RadioSignal", Boom, 4.0, Events);
	Check(Events.Fires.size() == 1 && Events.Fires[0].Shooter == I.KeyOf(201) && !Events.Fires[0].bTarget && Events.Fires[0].Location.Y == 601010.0
		&& Events.Fires[0].Velocity.X == 800.0 && Events.Fires[0].RangeM == 2500.0 && Events.Fires[0].Munition == Kind(2, 9, 105, 2, 1)
		&& Events.Detonations.size() == 1 && Events.Detonations[0].Result == 3,
		"WeaponFire: chi spara per NOME d'oggetto, il bersaglio che non conosciamo, dove, la velocita', la gittata; MunitionDetonation al suolo; le altre si ignorano");

	Section("Pubblicare: gli attributi di un'entita' nostra");
	Entities::FEntityState Truth;
	Truth.Position = Position;
	Truth.Orientation = (Level * FQuatD::FromAxisAngle(FEcef{ 0.0, 0.0, 1.0 }, 0.4)).Normalized();
	Truth.Velocity = Truth.Orientation.Rotate(FEcef{ 150.0, 0.0, 0.0 });
	Truth.AngularVelocity = FEcef{ 0.0, 0.0, 0.05 };
	Truth.Acceleration = Dis::WorldAcceleration(Entities::EDeadReckoning::RVB, FEcef{ 2.0, 0.0, 0.0 }, Truth.Velocity, Truth.Orientation, Truth.AngularVelocity);
	Entities::FEntityAppearance Look;
	Look.bEngineOn = true;
	Look.Damage = 1;
	const FValues Mine = EncodeEntity(Truth, Entities::EDeadReckoning::RVB, Kind(1, 2, 105, 1), Dis::FEntityId{ 1, 3001, 1 }, "GEOWORLD", 1, Look, true);
	const FValues SpatialOnly = EncodeEntity(Truth, Entities::EDeadReckoning::RVB, Kind(1, 2, 105, 1), Dis::FEntityId{ 1, 3001, 1 }, "GEOWORLD", 1, Look, false);
	FRprTranslator Loop(Settings);
	FRprTranslator::FOutput Received;
	Loop.Discover(301, "GeoWorld", 5.0);
	Loop.Reflect(301, Mine, 5.0, Received);
	const FEntityUpdate* R = Received.Updates.empty() ? nullptr : &Received.Updates[0];
	Check(Mine.size() == 7 && SpatialOnly.size() == 1 && R && R->Label == "GEOWORLD" && R->Appearance.Damage == 1 && R->Appearance.bEngineOn
		&& (R->State.Position - Truth.Position).Length() < 1e-6 && (R->State.Orientation.Conjugate() * Truth.Orientation).AngleRad() < 1e-6
		&& (R->State.Velocity - Truth.Velocity).Length() < 1e-3 && (R->State.Acceleration - Truth.Acceleration).Length() < 1e-3,
		"tutti gli attributi (o solo Spatial); riletti dal nostro traduttore: posizione, assetto, velocita', l'accelerazione RVB nel mondo");
}

int main()
{
	std::printf("=====================================================\n");
	std::printf(" GeoEntities -- HLA: la codifica e l'RPR-FOM 2.0\n");
	std::printf("=====================================================\n");
	TestEncoding();
	TestSpatial();
	TestRecords();
	TestTranslator();
	std::printf("\n=====================================================\n");
	std::printf(" RISULTATO: %d passati, %d falliti\n", GPassed, GFailed);
	std::printf("=====================================================\n");
	return GFailed == 0 ? 0 : 1;
}
