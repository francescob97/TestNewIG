// =============================================================================
//  RigDrive.h -- Chi muove le parti, a ogni frame. STRATO: C++ PURO.
//
//  Il descrittore (ModelDescriptor.h) dice CHE COSA si muove e PERCHE'; qui
//  si fa: dato il rig, il descrittore agganciato, quello che arriva dai
//  protocolli e dai comandi, il moto dell'entita' e il tempo, si calcola lo
//  stato del rig (valori dei DOF, moti in piu' delle parti, maschere delle
//  sequenze). Tutte le cause si SOMMANO sulla posa di ogni parte, nella
//  convenzione di DIS (Articulation.h); poi una parte che e' un DOF la riceve
//  come valori del DOF (con i suoi limiti), le altre come moto attorno al
//  perno.
//
//  BindDescriptor si fa una volta, quando il modello si legge (sul thread di
//  lavoro): i nomi diventano indici, i perni e i punti del descrittore (nel
//  sistema della radice) diventano punti delle loro parti, cosi' seguono la
//  parte quando si muove. DriveRig si fa a ogni frame, per entita'.
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "Models/Articulation.h"
#include "Models/ModelDescriptor.h"
#include "Models/ModelRig.h"

namespace GeoWorld::Models
{
	struct FBoundDescriptor
	{
		FModelDescriptor Desc;
		/** La parte di ogni voce (-1: la parte non c'e', e lo dice un avviso). */
		std::vector<int32_t> ArticulationPart, ProceduralPart, CurvePart, AttachPart;
		/** Lo switch (sequenza) del rig di ogni voce di "sequences". */
		std::vector<int32_t> SequenceSwitch;
		/** I punti di attacco e gli estremi dei cavi nel sistema della loro parte. */
		std::vector<std::array<double, 3>> AttachLocal;
		std::vector<std::array<int32_t, 2>> CablePart;
		std::vector<std::array<std::array<double, 3>, 2>> CableLocal;
		/** La lunghezza di ogni cavo (dalla freccia, se il descrittore non la dice). */
		std::vector<double> CableLength;
		std::vector<std::string> Warnings;

		bool IsEmpty() const { return Desc.IsEmpty(); }
	};

	/** Una parte per nome (maiuscole a parte); "root" e' la radice. -1 se non c'e'. */
	inline int32_t FindPartByName(const FModelRig& Rig, const std::string& Name)
	{
		const std::string Wanted = LowerCaseCopy(Name);
		if (Wanted == "root" || Wanted == "radice") { return 0; }
		for (size_t I = 0; I < Rig.Parts.size(); ++I) { if (LowerCaseCopy(Rig.Parts[I].Name) == Wanted) { return static_cast<int32_t>(I); } }
		return -1;
	}

	namespace DriveDetail
	{
		/** Dalla radice al sistema di una parte, a riposo. */
		inline FAffine RootToPartAtRest(const FModelRig& Rig, int32_t Part)
		{
			return PartToRoot(Rig, DefaultRigState(Rig), Part).Inverse();
		}

		inline std::array<double, 3> ToPart(const FModelRig& Rig, int32_t Part, const double Root[3])
		{
			double Local[3];
			RootToPartAtRest(Rig, Part).ApplyPoint(Root, Local);
			return { Local[0], Local[1], Local[2] };
		}

		/** Un angolo in (-180, 180]. */
		inline double Wrap(double Degrees)
		{
			double A = std::fmod(Degrees, 360.0);
			if (A > 180.0) { A -= 360.0; }
			if (A <= -180.0) { A += 360.0; }
			return A;
		}
	}

	/**
	 * Aggancia il descrittore al rig. Il rig si tocca (i perni che il
	 * descrittore dice), quindi va fatto prima di condividerlo.
	 */
	inline FBoundDescriptor BindDescriptor(const FModelDescriptor& Desc, FModelRig& Rig)
	{
		using namespace DriveDetail;
		FBoundDescriptor Out;
		Out.Desc = Desc;
		Out.Warnings = Desc.Warnings;
		std::string Names;
		for (size_t I = 0; I < Rig.Parts.size() && I < 40; ++I) { Names += (I ? ", " : "") + Rig.Parts[I].Name; }
		const auto Resolve = [&](const std::string& Name, const char* What) -> int32_t
		{
			const int32_t Part = FindPartByName(Rig, Name);
			if (Part < 0 && !Desc.bAutomatic) { Out.Warnings.push_back(std::string(What) + ": la parte '" + Name + "' non c'e' (ci sono: " + Names + ")"); }
			return Part;
		};
		for (const FDescArticulation& A : Desc.Articulations)
		{
			const int32_t Part = Resolve(A.Part, "articolazione");
			Out.ArticulationPart.push_back(Part);
			if (Part >= 0 && A.bPivot)
			{
				const std::array<double, 3> Local = ToPart(Rig, Part, A.Pivot);
				for (int I = 0; I < 3; ++I) { Rig.Parts[static_cast<size_t>(Part)].Pivot[I] = Local[static_cast<size_t>(I)]; }
			}
		}
		for (const FDescProcedural& P : Desc.Procedural) { Out.ProceduralPart.push_back(Resolve(P.Part, "regola")); }
		for (const FDescCurve& C : Desc.Curves) { Out.CurvePart.push_back(Resolve(C.Part, "curva")); }
		for (const FDescSequence& S : Desc.Sequences)
		{
			const int32_t Found = Rig.FindSwitch(S.Name);
			int32_t Switch = -1;
			for (size_t I = 0; I < Rig.Switches.size(); ++I)
			{
				if (Rig.Switches[I].bSequence && LowerCaseCopy(Rig.Switches[I].Name) == LowerCaseCopy(S.Name)) { Switch = static_cast<int32_t>(I); }
			}
			if (Switch < 0) { Out.Warnings.push_back("sequenza '" + S.Name + "': non c'e'" + (Found >= 0 ? " (e' uno switch, non una sequenza)" : "")); }
			Out.SequenceSwitch.push_back(Switch);
		}
		for (const FDescAttachPoint& A : Desc.AttachPoints)
		{
			const int32_t Part = Resolve(A.Part, "punto di attacco");
			Out.AttachPart.push_back(Part);
			Out.AttachLocal.push_back(Part >= 0 ? ToPart(Rig, Part, A.Position) : std::array<double, 3>{ A.Position[0], A.Position[1], A.Position[2] });
		}
		for (const FDescCable& C : Desc.Cables)
		{
			const int32_t From = Resolve(C.From.Part, "cavo"), To = Resolve(C.To.Part, "cavo");
			Out.CablePart.push_back({ From, To });
			Out.CableLocal.push_back({ From >= 0 ? ToPart(Rig, From, C.From.Position) : std::array<double, 3>{ C.From.Position[0], C.From.Position[1], C.From.Position[2] },
				To >= 0 ? ToPart(Rig, To, C.To.Position) : std::array<double, 3>{ C.To.Position[0], C.To.Position[1], C.To.Position[2] } });
			const double D[3] = { C.To.Position[0] - C.From.Position[0], C.To.Position[1] - C.From.Position[1], C.To.Position[2] - C.From.Position[2] };
			const double Chord = std::sqrt(D[0] * D[0] + D[1] * D[1] + D[2] * D[2]);
			Out.CableLength.push_back(C.Length > 0.0 ? C.Length : (C.Sag > 0.0 ? CatenaryLengthFromSag(Chord, C.Sag) : Chord));
		}
		return Out;
	}

	/** Quello che serve a DriveRig dal mondo, a ogni frame. */
	struct FDriveInputs
	{
		/** Secondi, monotòni (il tempo nostro). */
		double Time = 0.0;
		/** La velocita' lungo l'avanti del corpo (m/s, negativa in retromarcia). */
		double ForwardSpeed = 0.0;
		/** La velocita' d'imbardata (gradi al secondo, positiva a destra). */
		double YawRateDeg = 0.0;
		bool bEngineOn = true;
		/** Le articolazioni dai protocolli (gradi e metri, convenzione di DIS). */
		const std::vector<FArticulationValue>* Protocol = nullptr;
	};

	struct FCurvePlay
	{
		bool bActive = false;
		bool bReverse = false;
		double Start = 0.0;
		double Speed = 1.0;
		/** Il valore quando la curva e' ferma (all'inizio quello della prima chiave). */
		double Hold = 0.0;
	};

	/** Lo stato di guida di un'entita' (quello che dura fra un frame e l'altro). */
	struct FRigDrive
	{
		bool bInitialized = false;
		double LastTime = 0.0;
		double SequenceStart = 0.0;
		/** Per parte: i valori di base dei DOF (quelli del file, o quelli di geo.Entities.Dof). */
		std::vector<FDofValues> DofBase;
		/** Per parte: la posa data a mano (geo.Entities.Articulate su una parte). */
		std::vector<FPartPose> Manual;
		/** Le articolazioni date dai comandi (per nome, o come DIS e CIGI): valgono come quelle dei protocolli, e le sostituiscono. */
		std::vector<FArticulationValue> Commanded;
		/** Per regola procedurale: l'angolo raggiunto e la velocita' attuale (i rotori accelerano e rallentano). */
		std::vector<double> ProceduralAngle, ProceduralRpm;
		std::vector<FCurvePlay> Curves;
		/** Le velocita' integrate (le articolazioni date come "rate"). */
		std::vector<std::pair<std::string, double>> RateTotals;
	};

	inline void InitDrive(const FModelRig& Rig, const FBoundDescriptor& Bound, FRigDrive& Drive, double Time)
	{
		Drive = FRigDrive{};
		Drive.bInitialized = true;
		Drive.LastTime = Time;
		Drive.SequenceStart = Time;
		for (const FRigPart& Part : Rig.Parts)
		{
			Drive.DofBase.push_back(FDofValues::Current(Part.Dof));
			Drive.Manual.push_back(FPartPose{});
		}
		Drive.ProceduralAngle.assign(Bound.Desc.Procedural.size(), 0.0);
		Drive.ProceduralRpm.assign(Bound.Desc.Procedural.size(), 0.0);
		for (const FDescCurve& C : Bound.Desc.Curves)
		{
			FCurvePlay Play;
			Play.Hold = C.Curve.Sample(0.0);
			Drive.Curves.push_back(Play);
		}
	}

	/** Fa partire una curva (all'indietro: dalla fine all'inizio). false se non c'e'. */
	inline bool PlayCurve(const FBoundDescriptor& Bound, FRigDrive& Drive, const std::string& Name, bool bReverse, double Time, double Speed = 1.0)
	{
		for (size_t I = 0; I < Bound.Desc.Curves.size() && I < Drive.Curves.size(); ++I)
		{
			if (LowerCaseCopy(Bound.Desc.Curves[I].Name) != LowerCaseCopy(Name)) { continue; }
			FCurvePlay& Play = Drive.Curves[I];
			Play.bActive = true;
			Play.bReverse = bReverse;
			Play.Start = Time;
			Play.Speed = Speed > 0.0 ? Speed : 1.0;
			return true;
		}
		return false;
	}

	/** Ferma una curva dov'e'. */
	inline bool StopCurve(const FBoundDescriptor& Bound, FRigDrive& Drive, const std::string& Name, double Time)
	{
		for (size_t I = 0; I < Bound.Desc.Curves.size() && I < Drive.Curves.size(); ++I)
		{
			if (LowerCaseCopy(Bound.Desc.Curves[I].Name) != LowerCaseCopy(Name)) { continue; }
			FCurvePlay& Play = Drive.Curves[I];
			const FScalarCurve& Curve = Bound.Desc.Curves[I].Curve;
			if (Play.bActive)
			{
				const double T = std::min((Time - Play.Start) * Play.Speed, Curve.Duration());
				Play.Hold = Curve.Sample(Play.bReverse ? Curve.Duration() - T : T);
			}
			Play.bActive = false;
			return true;
		}
		return false;
	}

	/** Mette (o sostituisce) un'articolazione data da un comando. */
	inline void SetCommanded(FRigDrive& Drive, const FArticulationValue& Value)
	{
		for (FArticulationValue& V : Drive.Commanded)
		{
			if (V.Source == Value.Source && V.Id == Value.Id && V.Name == Value.Name && V.Motion == Value.Motion && V.bRate == Value.bRate) { V = Value; return; }
		}
		Drive.Commanded.push_back(Value);
	}

	/**
	 * Lo stato del rig adesso. State va preparato con DefaultRigState (le pose
	 * delle animazioni dei file restano quelle che sono: qui si toccano i DOF,
	 * i moti in piu' e le maschere delle sequenze).
	 */
	inline void DriveRig(const FModelRig& Rig, const FBoundDescriptor& Bound, const FDriveInputs& In, FRigDrive& Drive, FRigState& State)
	{
		using namespace DriveDetail;
		if (!Drive.bInitialized) { InitDrive(Rig, Bound, Drive, In.Time); }
		const double Dt = std::clamp(In.Time - Drive.LastTime, 0.0, 0.5);
		Drive.LastTime = In.Time;
		const FModelDescriptor& D = Bound.Desc;
		std::vector<FPartPose> Acc(Rig.Parts.size());

		// 1. Le articolazioni: dei protocolli, sostituite da quelle dei comandi con la stessa chiave.
		std::vector<FArticulationValue> Effective;
		if (In.Protocol) { Effective = *In.Protocol; }
		for (const FArticulationValue& C : Drive.Commanded)
		{
			bool bReplaced = false;
			for (FArticulationValue& E : Effective)
			{
				if (E.Source == C.Source && E.Id == C.Id && E.Name == C.Name && E.Motion == C.Motion && E.bRate == C.bRate) { E = C; bReplaced = true; }
			}
			if (!bReplaced) { Effective.push_back(C); }
		}
		for (const FArticulationValue& V : Effective)
		{
			double Value = V.Value;
			if (V.bRate)
			{
				const std::string Key = std::to_string(static_cast<int>(V.Source)) + ":" + std::to_string(V.Id) + ":" + V.Name + ":" + std::to_string(static_cast<int>(V.Motion));
				auto It = std::find_if(Drive.RateTotals.begin(), Drive.RateTotals.end(), [&](const auto& P) { return P.first == Key; });
				if (It == Drive.RateTotals.end()) { Drive.RateTotals.emplace_back(Key, 0.0); It = Drive.RateTotals.end() - 1; }
				It->second += V.Value * Dt;
				Value = It->second;
			}
			for (size_t I = 0; I < D.Articulations.size(); ++I)
			{
				const FDescArticulation& A = D.Articulations[I];
				const int32_t Part = I < Bound.ArticulationPart.size() ? Bound.ArticulationPart[I] : -1;
				if (Part < 0 || A.Source != V.Source) { continue; }
				if (A.Source == EArticulationSource::Name ? LowerCaseCopy(A.Name) != LowerCaseCopy(V.Name) : A.Id != V.Id) { continue; }
				if (!A.bAnyMotion && A.Source != EArticulationSource::Name && A.Motion != V.Motion) { continue; }
				const EMotion Motion = A.bAnyMotion ? V.Motion : A.Motion;
				double Contribution = Value * A.Scale * A.Sign + A.Offset;
				if (A.bLimits) { Contribution = std::clamp(Contribution, A.Min, A.Max); }
				Acc[static_cast<size_t>(Part)][Motion] += Contribution;
			}
		}

		// 2. Le pose date a mano.
		for (size_t I = 0; I < Acc.size() && I < Drive.Manual.size(); ++I)
		{
			for (int M = 0; M < MotionCount; ++M) { Acc[I].Value[M] += Drive.Manual[I].Value[M]; }
		}

		// 3. Le regole procedurali.
		for (size_t I = 0; I < D.Procedural.size() && I < Drive.ProceduralAngle.size(); ++I)
		{
			const FDescProcedural& P = D.Procedural[I];
			const int32_t Part = I < Bound.ProceduralPart.size() ? Bound.ProceduralPart[I] : -1;
			if (Part < 0) { continue; }
			const bool bActive = P.When == EProceduralWhen::Always || (P.When == EProceduralWhen::Engine && In.bEngineOn)
				|| (P.When == EProceduralWhen::Moving && std::fabs(In.ForwardSpeed) > 0.3);
			double Angle = 0.0;
			if (P.Type == EProceduralType::Rotor)
			{
				// Il rotore insegue i giri voluti con una costante di tempo di 3 s: parte e si ferma piano.
				const double Target = bActive ? P.Rpm : 0.0;
				Drive.ProceduralRpm[I] += (Target - Drive.ProceduralRpm[I]) * (1.0 - std::exp(-Dt / 3.0));
				Drive.ProceduralAngle[I] = Wrap(Drive.ProceduralAngle[I] + Drive.ProceduralRpm[I] * 6.0 * Dt);
				Angle = Drive.ProceduralAngle[I];
			}
			else if (P.Type == EProceduralType::Wheel)
			{
				// Una ruota che va avanti gira "a muso in giu'": il punto davanti scende.
				Drive.ProceduralAngle[I] = Wrap(Drive.ProceduralAngle[I] - In.ForwardSpeed / P.Radius * 57.29577951308232 * Dt);
				Angle = Drive.ProceduralAngle[I];
			}
			else
			{
				// Lo sterzo di una bicicletta equivalente: tan(angolo) = passo * velocita' d'imbardata / velocita'.
				const double Speed = std::max(1.0, std::fabs(In.ForwardSpeed));
				const double Steer = std::atan(P.Wheelbase * In.YawRateDeg * DegreesToRadians / Speed) / DegreesToRadians;
				Angle = std::clamp(In.ForwardSpeed < 0.0 ? -Steer : Steer, -P.MaxAngle, P.MaxAngle);
			}
			Acc[static_cast<size_t>(Part)][P.Motion] += P.Sign * Angle;
		}

		// 4. Le curve.
		for (size_t I = 0; I < D.Curves.size() && I < Drive.Curves.size(); ++I)
		{
			const FDescCurve& C = D.Curves[I];
			const int32_t Part = I < Bound.CurvePart.size() ? Bound.CurvePart[I] : -1;
			FCurvePlay& Play = Drive.Curves[I];
			double Value = Play.Hold;
			if (Play.bActive)
			{
				const double Duration = C.Curve.Duration();
				const double T = (In.Time - Play.Start) * Play.Speed;
				if (T >= Duration)
				{
					Play.bActive = false;
					Play.Hold = C.Curve.Sample(Play.bReverse ? 0.0 : Duration);
					Value = Play.Hold;
				}
				else
				{
					Value = C.Curve.Sample(Play.bReverse ? Duration - T : T);
				}
			}
			if (Part >= 0) { Acc[static_cast<size_t>(Part)][C.Motion] += C.Sign * Value; }
		}

		// 5. Alle parti: i DOF come valori (nei loro limiti), le altre come moto attorno al perno.
		if (State.Dofs.size() != Rig.Parts.size() || State.Extra.size() != Rig.Parts.size())
		{
			const FRigState Fresh = DefaultRigState(Rig);
			State.Dofs = Fresh.Dofs;
			State.Extra = Fresh.Extra;
			if (State.Poses.size() != Rig.Parts.size()) { State.Poses = Fresh.Poses; }
			if (State.Masks.size() != Rig.Switches.size()) { State.Masks = Fresh.Masks; }
		}
		for (size_t I = 0; I < Rig.Parts.size(); ++I)
		{
			const FRigPart& Part = Rig.Parts[I];
			if (Part.Kind == EPartKind::Dof)
			{
				FDofValues Values = I < Drive.DofBase.size() ? Drive.DofBase[I] : FDofValues::Current(Part.Dof);
				PoseToDof(Acc[I], Values);
				State.Dofs[I] = ClampDof(Part.Dof, Values);
				State.Extra[I] = FPartPose{};
			}
			else
			{
				State.Extra[I] = Acc[I];
			}
		}

		// 6. Le sequenze di OpenFlight: il fotogramma dal tempo (il descrittore puo' cambiarne i tempi o spegnerle).
		for (size_t S = 0; S < Rig.Switches.size() && S < State.Masks.size(); ++S)
		{
			const FRigSwitch& Switch = Rig.Switches[S];
			if (!Switch.bSequence) { continue; }
			double Loop = Switch.LoopDuration, Last = Switch.LastFrameDuration;
			int32_t Count = Switch.LoopCount;
			bool bSwing = Switch.bSwing, bEnabled = true;
			for (size_t K = 0; K < D.Sequences.size() && K < Bound.SequenceSwitch.size(); ++K)
			{
				if (Bound.SequenceSwitch[K] != static_cast<int32_t>(S)) { continue; }
				const FDescSequence& Seq = D.Sequences[K];
				bEnabled = Seq.bEnabled;
				if (Seq.LoopDuration >= 0.0) { Loop = Seq.LoopDuration; Last = 0.0; }
				if (Seq.LoopCount >= 0) { Count = Seq.LoopCount; }
				if (Seq.Swing >= 0) { bSwing = Seq.Swing != 0; }
			}
			State.Masks[S] = bEnabled ? SequenceFrame(Switch.ChildCount, Loop, Last, Count, bSwing, In.Time - Drive.SequenceStart) : 0;
		}
	}

	/** Un punto di attacco adesso: dal suo sistema (X avanti, Y destra, Z alto, con l'orientamento del descrittore) alla radice. */
	inline FAffine AttachPointToRoot(const FModelRig& Rig, const FRigState& State, const FBoundDescriptor& Bound, size_t Index)
	{
		if (Index >= Bound.Desc.AttachPoints.size()) { return FAffine::Identity(); }
		const FDescAttachPoint& A = Bound.Desc.AttachPoints[Index];
		const int32_t Part = Bound.AttachPart[Index];
		const std::array<double, 3>& L = Bound.AttachLocal[Index];
		const FAffine Local = FAffine::Translation(L[0], L[1], L[2]) * ActorRotation(A.Yaw, A.Pitch, A.Roll);
		return Part >= 0 ? PartToRoot(Rig, State, Part) * Local : Local;
	}

	/** I punti di un cavo adesso, nella radice (gli estremi seguono le loro parti). */
	inline std::vector<std::array<double, 3>> CableToRoot(const FModelRig& Rig, const FRigState& State, const FBoundDescriptor& Bound, size_t Index)
	{
		if (Index >= Bound.Desc.Cables.size()) { return {}; }
		double Ends[2][3];
		for (int E = 0; E < 2; ++E)
		{
			const int32_t Part = Bound.CablePart[Index][static_cast<size_t>(E)];
			const std::array<double, 3>& L = Bound.CableLocal[Index][static_cast<size_t>(E)];
			const double Local[3] = { L[0], L[1], L[2] };
			if (Part >= 0) { PartToRoot(Rig, State, Part).ApplyPoint(Local, Ends[E]); }
			else { for (int I = 0; I < 3; ++I) { Ends[E][I] = Local[I]; } }
		}
		return CatenaryPoints(Ends[0], Ends[1], Bound.CableLength[Index], Bound.Desc.Cables[Index].Segments);
	}
}
