// =============================================================================
//  ModelDescriptor.h -- Quello che il file del modello non dice. STRATO: C++ PURO.
//
//  Un modello sa la sua forma; non sa che la sua "torretta" e' il parametro
//  articolato 4096 di DIS, che il rotore gira a 280 giri al minuto, che il
//  carrello scende in 8 secondi, dove si agganciano i missili. Lo dice un
//  DESCRITTORE: un JSON accanto al modello, con lo stesso nome
//  (f16.flt -> f16.geoworld.json), o indicato dalla regola della tabella
//  (desc <file>). Vale anche dopo una conversione (f16.ive -> f16.flt).
//
//      {
//        "articulations": [
//          { "dis": 4096, "part": "turret" },                 la torretta (DIS: classe 4096, gli assi
//                                                             vengono dalla metrica: 11 azimut -> yaw)
//          { "dis": 4429, "part": "gun", "motion": "pitch" }, un parametro preciso (4416 + 13, elevazione)
//          { "cigi": 2, "part": "gun" },                      l'Articulated Part Control di CIGI
//          { "name": "flaps", "part": "flap_l", "motion": "pitch", "sign": -1,
//            "min": -5, "max": 40, "pivot": [1.2, -3.0, 0.4] }
//        ],
//        "procedural": [
//          { "part": "main_rotor", "type": "rotor", "rpm": 280, "when": "engine" },
//          { "part": "wheel_fl", "type": "wheel", "radius": 0.45 },
//          { "part": "wheel_fl", "type": "steer", "wheelbase": 3.2, "max": 35 }
//        ],
//        "curves": [
//          { "name": "gear", "part": "gear_main", "motion": "pitch",
//            "keys": [[0, 0], [8, 95]], "interpolation": "smooth" }
//        ],
//        "sequences": [ { "name": "rotor_blur", "loop_duration": 0.25 } ],
//        "attach_points": [
//          { "name": "station 1", "station": 1, "part": "root", "position": [1.2, -3.0, -0.4] }
//        ],
//        "cables": [
//          { "name": "line", "from": { "part": "root", "position": [0, -10, 30] },
//            "to": { "part": "root", "position": [0, 290, 30] }, "sag": 8, "segments": 24, "radius": 0.03 }
//        ]
//      }
//
//  Le COORDINATE sono quelle del rig (geomodel_info): assi dell'attore (avanti,
//  destra, alto), metri, dopo le correzioni della regola. Gli ANGOLI sono nella
//  convenzione di DIS (imbardata a destra, beccheggio in su: Articulation.h).
//
//  Le sezioni dei pezzi dopo (thermal, collision, damage, lights, effects) si
//  leggono nei loro file: qui si tiene il documento (Raw) e non si protesta.
//
//  Senza descrittore, un descrittore AUTOMATICO dai nomi delle parti
//  (AutoDescriptor): i rotori girano, le eliche girano, le ruote rotolano, la
//  torretta e la canna rispondono a DIS. E' un aiuto, non una garanzia: lo si
//  dice in geo.Entities.Dof.
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "Models/Articulation.h"
#include "Models/Json.h"
#include "Models/ModelFiles.h"
#include "Models/ModelRig.h"

namespace GeoWorld::Models
{
	/** Il descrittore accanto al modello: f16.flt -> f16.geoworld.json, nella stessa cartella. */
	inline std::string DescriptorPathBeside(const std::string& ModelPath)
	{
		std::string Stem = FileNameOf(ModelPath);
		const size_t Dot = Stem.find_last_of('.');
		if (Dot != std::string::npos) { Stem = Stem.substr(0, Dot); }
		return JoinPath(DirectoryOf(ModelPath), Stem + ".geoworld.json");
	}

	/** Da dove arriva un'articolazione: DIS (il tipo di parametro), CIGI (l'id della parte), un nome (i comandi). */
	enum class EArticulationSource : uint8_t { Dis, Cigi, Name };

	inline const char* ArticulationSourceName(EArticulationSource Source)
	{
		switch (Source)
		{
		case EArticulationSource::Dis: return "DIS";
		case EArticulationSource::Cigi: return "CIGI";
		default: return "nome";
		}
	}

	/**
	 * Un valore di un'articolazione, come arriva da un protocollo (gia'
	 * tradotto: gradi e metri, convenzione di DIS). Rate: e' una velocita'
	 * (gradi o metri al secondo), da integrare.
	 */
	struct FArticulationValue
	{
		EArticulationSource Source = EArticulationSource::Dis;
		/** DIS: la CLASSE della parte (multiplo di 32: 4096 torretta, 4416 cannone...). CIGI: l'id della parte. */
		uint32_t Id = 0;
		std::string Name;
		EMotion Motion = EMotion::Yaw;
		double Value = 0.0;
		bool bRate = false;
	};

	/**
	 * Un parametro articolato di DIS: il tipo e' classe (multiplo di 32) + metrica.
	 * Metriche: 1 posizione, 3 estensione, 5 x, 7 y, 9 z, 11 azimut, 13
	 * elevazione, 15 rotazione; il numero dopo (pari) e' la sua velocita'.
	 * false se la metrica non e' un asse che sappiamo muovere.
	 */
	inline bool DisMetricToMotion(uint32_t Metric, EMotion& Motion, bool& bRate)
	{
		bRate = Metric % 2 == 0;
		switch (bRate ? Metric - 1 : Metric)
		{
		case 1: case 3: case 5: Motion = EMotion::X; return true;
		case 7: Motion = EMotion::Y; return true;
		case 9: Motion = EMotion::Z; return true;
		case 11: Motion = EMotion::Yaw; return true;
		case 13: Motion = EMotion::Pitch; return true;
		case 15: Motion = EMotion::Roll; return true;
		default: return false;
		}
	}

	/** Il nome di alcune classi di parti di DIS (per i messaggi). */
	inline const char* DisPartClassName(uint32_t Class)
	{
		switch (Class)
		{
		case 1024: return "timone"; case 1056: return "flap sinistro"; case 1088: return "flap destro";
		case 1120: return "alettone sinistro"; case 1152: return "alettone destro"; case 1184: return "rotore principale";
		case 1216: return "rotore di coda"; case 3072: return "carrello"; case 4096: return "torretta 1";
		case 4128: return "torretta 2"; case 4416: return "cannone 1"; case 4448: return "cannone 2";
		case 4736: return "lanciatore 1"; case 5344: return "radar 1";
		default: return "";
		}
	}

	struct FDescArticulation
	{
		EArticulationSource Source = EArticulationSource::Name;
		uint32_t Id = 0;
		std::string Name;
		std::string Part;
		/** Un asse solo (bAnyMotion = false), o tutti quelli che arrivano (DIS per classe, CIGI). */
		bool bAnyMotion = true;
		EMotion Motion = EMotion::Yaw;
		double Sign = 1.0, Scale = 1.0, Offset = 0.0;
		bool bLimits = false;
		double Min = 0.0, Max = 0.0;
		bool bPivot = false;
		double Pivot[3] = { 0, 0, 0 };
	};

	enum class EProceduralType : uint8_t { Rotor, Wheel, Steer };
	enum class EProceduralWhen : uint8_t { Always, Engine, Moving };

	struct FDescProcedural
	{
		std::string Part;
		EProceduralType Type = EProceduralType::Rotor;
		EMotion Motion = EMotion::Yaw;
		EProceduralWhen When = EProceduralWhen::Always;
		double Rpm = 300.0;
		double Radius = 0.4;
		double Wheelbase = 3.0;
		double MaxAngle = 35.0;
		double Sign = 1.0;
	};

	struct FDescCurve
	{
		std::string Name;
		std::string Part;
		EMotion Motion = EMotion::Pitch;
		double Sign = 1.0;
		FScalarCurve Curve;
	};

	struct FDescSequence
	{
		std::string Name;
		bool bEnabled = true;
		double LoopDuration = -1.0;   // < 0: quella del file
		int32_t LoopCount = -1;       // < 0: quella del file
		int32_t Swing = -1;           // < 0: quello del file
	};

	struct FDescAttachPoint
	{
		std::string Name;
		/** La stazione di DIS (i parametri "attached part": 1, 2, 3...); 0 nessuna. */
		uint32_t Station = 0;
		std::string Part;
		double Position[3] = { 0, 0, 0 };
		double Yaw = 0.0, Pitch = 0.0, Roll = 0.0;
	};

	struct FDescCableEnd
	{
		std::string Part;
		double Position[3] = { 0, 0, 0 };
	};

	struct FDescCable
	{
		std::string Name;
		FDescCableEnd From, To;
		/** La lunghezza (m); se 0, dalla freccia (Sag) come se gli estremi fossero alla stessa quota; se anche 0, dritto. */
		double Length = 0.0;
		double Sag = 0.0;
		int32_t Segments = 16;
		double Radius = 0.02;
		uint8_t Rgba[4] = { 40, 40, 40, 255 };
	};

	struct FModelDescriptor
	{
		std::vector<FDescArticulation> Articulations;
		std::vector<FDescProcedural> Procedural;
		std::vector<FDescCurve> Curves;
		std::vector<FDescSequence> Sequences;
		std::vector<FDescAttachPoint> AttachPoints;
		std::vector<FDescCable> Cables;
		/** Il documento intero: le sezioni dei pezzi dopo (thermal, collision, damage, lights) le leggono i loro file. */
		Json::FValue Raw;
		std::vector<std::string> Warnings;
		/** Fatto dai nomi delle parti, non letto da un file. */
		bool bAutomatic = false;

		bool IsEmpty() const
		{
			return Articulations.empty() && Procedural.empty() && Curves.empty() && Sequences.empty() && AttachPoints.empty() && Cables.empty();
		}

		/** Le parti che il descrittore nomina: il rig le deve tenere (FRigOptions::KeepNodes). */
		std::vector<std::string> NamedParts() const
		{
			std::vector<std::string> Out;
			const auto Add = [&Out](const std::string& Name)
			{
				if (!Name.empty() && Name != "root" && std::find(Out.begin(), Out.end(), Name) == Out.end()) { Out.push_back(Name); }
			};
			for (const FDescArticulation& A : Articulations) { Add(A.Part); }
			for (const FDescProcedural& P : Procedural) { Add(P.Part); }
			for (const FDescCurve& C : Curves) { Add(C.Part); }
			for (const FDescAttachPoint& A : AttachPoints) { Add(A.Part); }
			for (const FDescCable& C : Cables) { Add(C.From.Part); Add(C.To.Part); }
			return Out;
		}
	};

	namespace DescriptorDetail
	{
		inline bool ReadVector(const Json::FValue& V, double Out[3])
		{
			if (V.Size() != 3) { return false; }
			for (size_t I = 0; I < 3; ++I) { if (!V[I].IsNumber()) { return false; } Out[I] = V[I].Number; }
			return true;
		}

		inline std::string Where(const char* Section, size_t Index)
		{
			return std::string(Section) + "[" + std::to_string(Index) + "]";
		}
	}

	/** Legge un descrittore. Un JSON rotto e' un errore; una voce sbagliata e' un avviso (e la voce si salta). */
	inline bool ParseModelDescriptor(const std::string& Text, FModelDescriptor& Out, std::string& Error)
	{
		using namespace DescriptorDetail;
		Out = FModelDescriptor{};
		if (!Json::Parse(Text, Out.Raw, Error)) { return false; }
		const Json::FValue& Root = Out.Raw;
		if (!Root.IsObject()) { Error = "il descrittore non e' un oggetto JSON"; return false; }

		static const char* Known[] = { "articulations", "procedural", "curves", "sequences", "attach_points", "cables",
			"thermal", "collision", "damage", "lights", "effects", "comment" };
		for (const std::string& Key : Root.Keys)
		{
			if (std::find_if(std::begin(Known), std::end(Known), [&](const char* K) { return Key == K; }) == std::end(Known))
			{
				Out.Warnings.push_back("chiave sconosciuta '" + Key + "' (ignorata)");
			}
		}

		const Json::FValue& Articulations = Root["articulations"];
		for (size_t I = 0; I < Articulations.Size(); ++I)
		{
			const Json::FValue& J = Articulations[I];
			FDescArticulation A;
			A.Part = J["part"].StringOr("");
			if (J["dis"].IsNumber())
			{
				A.Source = EArticulationSource::Dis;
				const int64_t Type = J["dis"].IndexOr();
				if (Type < 0) { Out.Warnings.push_back(Where("articulations", I) + ": 'dis' vuole un numero intero"); continue; }
				A.Id = static_cast<uint32_t>(Type) & ~31u;
				EMotion Motion;
				bool bRate = false;
				if (Type % 32 != 0 && DisMetricToMotion(static_cast<uint32_t>(Type % 32), Motion, bRate))
				{
					A.bAnyMotion = false;
					A.Motion = Motion;
				}
			}
			else if (J["cigi"].IsNumber())
			{
				A.Source = EArticulationSource::Cigi;
				A.Id = static_cast<uint32_t>(std::max<int64_t>(0, J["cigi"].IndexOr(0)));
			}
			else if (J["name"].IsString())
			{
				A.Source = EArticulationSource::Name;
				A.Name = J["name"].String;
			}
			else
			{
				Out.Warnings.push_back(Where("articulations", I) + ": serve 'dis', 'cigi' o 'name'");
				continue;
			}
			if (A.Part.empty()) { Out.Warnings.push_back(Where("articulations", I) + ": manca 'part'"); continue; }
			if (J["motion"].IsString())
			{
				if (!ParseMotion(J["motion"].String, A.Motion))
				{
					Out.Warnings.push_back(Where("articulations", I) + ": 'motion' sconosciuto '" + J["motion"].String + "' (yaw, pitch, roll, x, y, z)");
					continue;
				}
				A.bAnyMotion = false;
			}
			if (A.Source == EArticulationSource::Name && A.bAnyMotion) { A.bAnyMotion = false; A.Motion = EMotion::Yaw; }
			A.Sign = J["sign"].NumberOr(1.0) < 0.0 ? -1.0 : 1.0;
			A.Scale = J["scale"].NumberOr(1.0);
			A.Offset = J["offset"].NumberOr(0.0);
			if (J["min"].IsNumber() || J["max"].IsNumber())
			{
				A.bLimits = true;
				A.Min = J["min"].NumberOr(-1e30);
				A.Max = J["max"].NumberOr(1e30);
			}
			A.bPivot = ReadVector(J["pivot"], A.Pivot);
			Out.Articulations.push_back(A);
		}

		const Json::FValue& Procedural = Root["procedural"];
		for (size_t I = 0; I < Procedural.Size(); ++I)
		{
			const Json::FValue& J = Procedural[I];
			FDescProcedural P;
			P.Part = J["part"].StringOr("");
			const std::string Type = J["type"].StringOr("");
			if (Type == "rotor" || Type == "propeller") { P.Type = EProceduralType::Rotor; P.Motion = Type == "propeller" ? EMotion::Roll : EMotion::Yaw; }
			else if (Type == "wheel") { P.Type = EProceduralType::Wheel; P.Motion = EMotion::Pitch; }
			else if (Type == "steer") { P.Type = EProceduralType::Steer; P.Motion = EMotion::Yaw; }
			else { Out.Warnings.push_back(Where("procedural", I) + ": 'type' sconosciuto '" + Type + "' (rotor, propeller, wheel, steer)"); continue; }
			if (P.Part.empty()) { Out.Warnings.push_back(Where("procedural", I) + ": manca 'part'"); continue; }
			if (J["motion"].IsString() && !ParseMotion(J["motion"].String, P.Motion))
			{
				Out.Warnings.push_back(Where("procedural", I) + ": 'motion' sconosciuto");
				continue;
			}
			const std::string When = J["when"].StringOr("always");
			P.When = When == "engine" ? EProceduralWhen::Engine : When == "moving" ? EProceduralWhen::Moving : EProceduralWhen::Always;
			P.Rpm = J["rpm"].NumberOr(P.Type == EProceduralType::Rotor ? 300.0 : 0.0);
			P.Radius = std::max(0.01, J["radius"].NumberOr(0.4));
			P.Wheelbase = std::max(0.1, J["wheelbase"].NumberOr(3.0));
			P.MaxAngle = J["max"].NumberOr(35.0);
			P.Sign = J["sign"].NumberOr(1.0) < 0.0 ? -1.0 : 1.0;
			Out.Procedural.push_back(P);
		}

		const Json::FValue& Curves = Root["curves"];
		for (size_t I = 0; I < Curves.Size(); ++I)
		{
			const Json::FValue& J = Curves[I];
			FDescCurve C;
			C.Name = J["name"].StringOr("");
			C.Part = J["part"].StringOr("");
			if (C.Name.empty() || C.Part.empty()) { Out.Warnings.push_back(Where("curves", I) + ": servono 'name' e 'part'"); continue; }
			if (J["motion"].IsString() && !ParseMotion(J["motion"].String, C.Motion))
			{
				Out.Warnings.push_back(Where("curves", I) + ": 'motion' sconosciuto");
				continue;
			}
			const std::string Interp = J["interpolation"].StringOr("linear");
			C.Curve.Interpolation = Interp == "step" ? ECurveInterpolation::Step : Interp == "smooth" ? ECurveInterpolation::Smooth : ECurveInterpolation::Linear;
			const Json::FValue& Keys = J["keys"];
			bool bOk = Keys.Size() > 0;
			double Previous = -1e30;
			for (size_t K = 0; K < Keys.Size() && bOk; ++K)
			{
				const Json::FValue& Key = Keys[K];
				if (Key.Size() != 2 || !Key[static_cast<size_t>(0)].IsNumber() || !Key[static_cast<size_t>(1)].IsNumber() || Key[static_cast<size_t>(0)].Number < Previous)
				{
					bOk = false;
					break;
				}
				Previous = Key[static_cast<size_t>(0)].Number;
				C.Curve.Keys.emplace_back(Key[static_cast<size_t>(0)].Number, Key[static_cast<size_t>(1)].Number);
			}
			if (!bOk) { Out.Warnings.push_back(Where("curves", I) + ": 'keys' vuole coppie [secondi, valore] con i tempi in ordine"); continue; }
			C.Sign = J["sign"].NumberOr(1.0) < 0.0 ? -1.0 : 1.0;
			Out.Curves.push_back(C);
		}

		const Json::FValue& Sequences = Root["sequences"];
		for (size_t I = 0; I < Sequences.Size(); ++I)
		{
			const Json::FValue& J = Sequences[I];
			FDescSequence S;
			S.Name = J["name"].StringOr("");
			if (S.Name.empty()) { Out.Warnings.push_back(Where("sequences", I) + ": manca 'name'"); continue; }
			S.bEnabled = J["enabled"].BoolOr(true);
			S.LoopDuration = J["loop_duration"].NumberOr(-1.0);
			S.LoopCount = static_cast<int32_t>(J["loop_count"].NumberOr(-1.0));
			S.Swing = J["swing"].IsBool() ? (J["swing"].Bool ? 1 : 0) : -1;
			Out.Sequences.push_back(S);
		}

		const Json::FValue& Attach = Root["attach_points"];
		for (size_t I = 0; I < Attach.Size(); ++I)
		{
			const Json::FValue& J = Attach[I];
			FDescAttachPoint A;
			A.Name = J["name"].StringOr("punto " + std::to_string(I));
			A.Station = static_cast<uint32_t>(std::max<int64_t>(0, J["station"].IndexOr(0)));
			A.Part = J["part"].StringOr("root");
			if (!ReadVector(J["position"], A.Position)) { Out.Warnings.push_back(Where("attach_points", I) + ": 'position' vuole [avanti, destra, alto]"); continue; }
			A.Yaw = J["yaw"].NumberOr(0.0);
			A.Pitch = J["pitch"].NumberOr(0.0);
			A.Roll = J["roll"].NumberOr(0.0);
			Out.AttachPoints.push_back(A);
		}

		const Json::FValue& Cables = Root["cables"];
		for (size_t I = 0; I < Cables.Size(); ++I)
		{
			const Json::FValue& J = Cables[I];
			FDescCable C;
			C.Name = J["name"].StringOr("cavo " + std::to_string(I));
			C.From.Part = J["from"]["part"].StringOr("root");
			C.To.Part = J["to"]["part"].StringOr("root");
			if (!ReadVector(J["from"]["position"], C.From.Position) || !ReadVector(J["to"]["position"], C.To.Position))
			{
				Out.Warnings.push_back(Where("cables", I) + ": 'from' e 'to' vogliono 'position' [avanti, destra, alto]");
				continue;
			}
			C.Length = std::max(0.0, J["length"].NumberOr(0.0));
			C.Sag = std::max(0.0, J["sag"].NumberOr(0.0));
			C.Segments = std::clamp(static_cast<int32_t>(J["segments"].NumberOr(16.0)), 1, 256);
			C.Radius = std::max(0.001, J["radius"].NumberOr(0.02));
			const Json::FValue& Colour = J["color"];
			for (size_t K = 0; K < 3 && K < Colour.Size(); ++K) { C.Rgba[K] = static_cast<uint8_t>(std::clamp(Colour[K].NumberOr(40.0), 0.0, 255.0)); }
			Out.Cables.push_back(C);
		}
		return true;
	}

	/**
	 * Un descrittore dai NOMI dei nodi, per i modelli che non ne hanno:
	 * "rotor" gira (quello di coda attorno all'asse laterale e piu' in
	 * fretta), "prop"/"elica" gira attorno all'asse avanti, "wheel"/"ruota"
	 * rotola (il raggio dalla meta' della misura piu' grande della sua
	 * geometria), "turret"/"torrett" risponde alla torretta 1 di DIS,
	 * "gun"/"cannon"/"barrel"/"canna" al cannone 1. Dai NODI del modello e non
	 * dalle parti del rig: un "rotor" che non e' un DOF il rig lo cuocerebbe nei
	 * vertici, se il descrittore non lo nominasse.
	 */
	inline FModelDescriptor AutoDescriptor(const FModel& Model)
	{
		FModelDescriptor Out;
		Out.bAutomatic = true;
		const auto Has = [](const std::string& Name, std::initializer_list<const char*> Words)
		{
			for (const char* Word : Words) { if (Name.find(Word) != std::string::npos) { return true; } }
			return false;
		};
		const auto Size = [&Model](const FModelNode& Node)
		{
			double Min[3] = { 1e30, 1e30, 1e30 }, Max[3] = { -1e30, -1e30, -1e30 };
			for (const int32_t M : Node.Meshes)
			{
				for (const FModelVertex& V : Model.Meshes[static_cast<size_t>(M)].Vertices)
				{
					for (int I = 0; I < 3; ++I) { Min[I] = std::min(Min[I], V.P[I]); Max[I] = std::max(Max[I], V.P[I]); }
				}
			}
			double Largest = 0.0;
			for (int I = 0; I < 3; ++I) { if (Max[I] >= Min[I]) { Largest = std::max(Largest, Max[I] - Min[I]); } }
			return Largest;
		};
		std::vector<std::string> Seen;
		for (size_t I = 1; I < Model.Nodes.size(); ++I)
		{
			const FModelNode& Node = Model.Nodes[I];
			const std::string Name = LowerCaseCopy(Node.Name);
			if (Name.empty() || std::find(Seen.begin(), Seen.end(), Name) != Seen.end()) { continue; }
			Seen.push_back(Name);
			if (Has(Name, { "rotor", "rotore" }))
			{
				FDescProcedural P;
				P.Part = Node.Name;
				const bool bTail = Has(Name, { "tail", "coda" });
				P.Motion = bTail ? EMotion::Pitch : EMotion::Yaw;
				P.Rpm = bTail ? 1400.0 : 300.0;
				P.When = EProceduralWhen::Engine;
				Out.Procedural.push_back(P);
			}
			else if (Has(Name, { "prop", "elica" }))
			{
				FDescProcedural P;
				P.Part = Node.Name;
				P.Motion = EMotion::Roll;
				P.Rpm = 1800.0;
				P.When = EProceduralWhen::Engine;
				Out.Procedural.push_back(P);
			}
			else if (Has(Name, { "wheel", "ruota" }))
			{
				FDescProcedural P;
				P.Part = Node.Name;
				P.Type = EProceduralType::Wheel;
				P.Motion = EMotion::Pitch;
				const double Diameter = Size(Node);
				P.Radius = Diameter > 0.05 ? 0.5 * Diameter : 0.4;
				Out.Procedural.push_back(P);
			}
			else if (Has(Name, { "turret", "torrett" }))
			{
				FDescArticulation A;
				A.Source = EArticulationSource::Dis;
				A.Id = 4096;
				A.Part = Node.Name;
				Out.Articulations.push_back(A);
			}
			else if (Has(Name, { "gun", "cannon", "barrel", "canna" }))
			{
				FDescArticulation A;
				A.Source = EArticulationSource::Dis;
				A.Id = 4416;
				A.Part = Node.Name;
				Out.Articulations.push_back(A);
			}
		}
		return Out;
	}
}
