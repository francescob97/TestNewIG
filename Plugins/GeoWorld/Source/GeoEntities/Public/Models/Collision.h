// =============================================================================
//  Collision.h -- Le forme delle entita', e chi tocca chi. STRATO: C++ PURO.
//
//  In un simulatore distribuito la dinamica e' dell'host: l'IG non fa
//  rimbalzare gli aerei. All'IG si chiede di ACCORGERSI e di DIRLO
//  (docs/modelli-design.md, sezione 7): due entita' che si toccano, un
//  aereo nel terreno, un segmento che colpisce qualcosa (la linea di vista,
//  le richieste di CIGI).
//
//  LE FORME, per parte, di due tipi:
//    - SCATOLE orientate (centro, assi, mezze misure);
//    - CAPSULE (un segmento con un raggio; una sfera e' una capsula lunga 0).
//  Vengono dal descrittore ("collision", coordinate del rig come il resto) o
//  da sole: la scatola della geometria di ogni parte. Sono nel sistema della
//  loro parte, quindi la seguono (una torretta girata ha la sua scatola
//  girata).
//
//  IL TEST in due tempi, come sempre:
//    1. chi e' vicino a chi: una griglia (FindPairs) con la sfera che
//       contiene ogni entita';
//    2. le forme vere: scatola contro scatola con gli ASSI SEPARATORI (15
//       assi: se su uno le proiezioni non si toccano, le scatole non si
//       toccano), capsula contro capsula con i punti piu' vicini di due
//       segmenti, capsula contro scatola con la ricerca del punto piu'
//       vicino (la distanza da una scatola lungo un segmento e' convessa).
//  I SEGMENTI (linea di vista, CIGI): contro la scatola il metodo delle
//  lastre, contro la capsula le due sfere e il cilindro.
//
//  Il mondo di queste forme e' l'ECEF, in metri (double: millimetri a 6000
//  km dal centro della Terra, abbastanza).
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Models/Articulation.h"
#include "Models/Json.h"
#include "Models/ModelRig.h"

namespace GeoWorld::Models
{
	enum class EShapeType : uint8_t { Box, Capsule };

	/** Una forma nel sistema della sua parte. */
	struct FCollisionShape
	{
		std::string Name;
		EShapeType Type = EShapeType::Box;
		int32_t Part = 0;
		/** Dal sistema della forma (centro nell'origine, assi della forma) a quello della parte. */
		FAffine Local;
		/** Scatola: le mezze misure lungo i suoi assi. Capsula: Half[0] la mezza lunghezza (lungo X). */
		double Half[3] = { 0.5, 0.5, 0.5 };
		double Radius = 0.0;
	};

	struct FCollisionModel
	{
		std::vector<FCollisionShape> Shapes;
		/** La massa (kg) per l'energia degli urti; 0: quella di serie del dominio. */
		double MassKg = 0.0;
		bool bFromDescriptor = false;
		std::vector<std::string> Warnings;
	};

	/** Una forma nel mondo (ECEF). */
	struct FWorldShape
	{
		EShapeType Type = EShapeType::Box;
		int32_t Part = 0;
		double Center[3] = { 0, 0, 0 };
		/** Gli assi della forma, versori: Axis[i] e' l'asse i. */
		double Axis[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
		double Half[3] = { 0, 0, 0 };
		double Radius = 0.0;
	};

	struct FContact
	{
		/** Il punto (circa a meta' della compenetrazione), la normale da A verso B, quanto si compenetrano. */
		double Point[3] = { 0, 0, 0 };
		double Normal[3] = { 0, 0, 1 };
		double Depth = 0.0;
	};

	namespace CollisionDetail
	{
		inline double Dot(const double A[3], const double B[3]) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }
		inline void Cross(const double A[3], const double B[3], double Out[3])
		{
			Out[0] = A[1] * B[2] - A[2] * B[1];
			Out[1] = A[2] * B[0] - A[0] * B[2];
			Out[2] = A[0] * B[1] - A[1] * B[0];
		}
		inline double Length(const double A[3]) { return std::sqrt(Dot(A, A)); }
		inline void Sub(const double A[3], const double B[3], double Out[3]) { for (int I = 0; I < 3; ++I) { Out[I] = A[I] - B[I]; } }
		inline void Lerp(const double A[3], const double B[3], double T, double Out[3]) { for (int I = 0; I < 3; ++I) { Out[I] = A[I] + (B[I] - A[I]) * T; } }

		/** Gli estremi del segmento di una capsula. */
		inline void CapsuleEnds(const FWorldShape& S, double P[3], double Q[3])
		{
			for (int I = 0; I < 3; ++I) { P[I] = S.Center[I] - S.Axis[0][I] * S.Half[0]; Q[I] = S.Center[I] + S.Axis[0][I] * S.Half[0]; }
		}

		/** Il punto della scatola piu' vicino a P. */
		inline void ClosestOnBox(const FWorldShape& B, const double P[3], double Out[3])
		{
			double D[3];
			Sub(P, B.Center, D);
			for (int I = 0; I < 3; ++I) { Out[I] = B.Center[I]; }
			for (int A = 0; A < 3; ++A)
			{
				const double T = std::clamp(Dot(D, B.Axis[A]), -B.Half[A], B.Half[A]);
				for (int I = 0; I < 3; ++I) { Out[I] += B.Axis[A][I] * T; }
			}
		}

		/** Il punto del segmento PQ piu' vicino a X: il parametro in [0, 1]. */
		inline double ClosestOnSegment(const double P[3], const double Q[3], const double X[3])
		{
			double D[3], W[3];
			Sub(Q, P, D);
			Sub(X, P, W);
			const double L = Dot(D, D);
			return L > 0.0 ? std::clamp(Dot(W, D) / L, 0.0, 1.0) : 0.0;
		}

		/** I punti piu' vicini di due segmenti (Ericson, Real-Time Collision Detection 5.1.9). */
		inline void ClosestSegmentSegment(const double P1[3], const double Q1[3], const double P2[3], const double Q2[3], double C1[3], double C2[3])
		{
			double D1[3], D2[3], R[3];
			Sub(Q1, P1, D1);
			Sub(Q2, P2, D2);
			Sub(P1, P2, R);
			const double A = Dot(D1, D1), E = Dot(D2, D2), F = Dot(D2, R);
			double S = 0.0, T = 0.0;
			if (A <= 1e-12 && E <= 1e-12) { S = T = 0.0; }
			else if (A <= 1e-12) { S = 0.0; T = std::clamp(F / E, 0.0, 1.0); }
			else
			{
				const double C = Dot(D1, R);
				if (E <= 1e-12) { T = 0.0; S = std::clamp(-C / A, 0.0, 1.0); }
				else
				{
					const double B = Dot(D1, D2), Denom = A * E - B * B;
					S = Denom > 1e-12 ? std::clamp((B * F - C * E) / Denom, 0.0, 1.0) : 0.0;
					T = (B * S + F) / E;
					if (T < 0.0) { T = 0.0; S = std::clamp(-C / A, 0.0, 1.0); }
					else if (T > 1.0) { T = 1.0; S = std::clamp((B - C) / A, 0.0, 1.0); }
				}
			}
			Lerp(P1, Q1, S, C1);
			Lerp(P2, Q2, T, C2);
		}

		/** Dalla distanza fra i punti piu' vicini di due forme "arrotondate" al contatto. */
		inline bool RoundContact(const double OnA[3], const double OnB[3], double RadiusA, double RadiusB, const double CenterA[3], const double CenterB[3], FContact& Out)
		{
			double D[3];
			Sub(OnB, OnA, D);
			const double Distance = Length(D);
			const double Reach = RadiusA + RadiusB;
			if (Distance > Reach) { return false; }
			if (Distance > 1e-9) { for (int I = 0; I < 3; ++I) { Out.Normal[I] = D[I] / Distance; } }
			else
			{
				// Il centro dentro l'altra forma: la normale dai centri.
				double C[3];
				Sub(CenterB, CenterA, C);
				const double L = Length(C);
				for (int I = 0; I < 3; ++I) { Out.Normal[I] = L > 1e-9 ? C[I] / L : (I == 2 ? 1.0 : 0.0); }
			}
			Out.Depth = Reach - Distance;
			for (int I = 0; I < 3; ++I) { Out.Point[I] = OnA[I] + Out.Normal[I] * (RadiusA - 0.5 * Out.Depth); }
			return true;
		}
	}

	/** Scatola contro scatola: gli assi separatori (i 3 di A, i 3 di B, i 9 prodotti). */
	inline bool OverlapBoxBox(const FWorldShape& A, const FWorldShape& B, FContact& Out)
	{
		using namespace CollisionDetail;
		double D[3];
		Sub(B.Center, A.Center, D);
		double Best = 1e300, BestAxis[3] = { 0, 0, 1 };
		const auto TestAxis = [&](const double Axis[3]) -> bool
		{
			const double L = Length(Axis);
			if (L < 1e-9) { return true; }  // due assi paralleli: il prodotto e' nullo, l'asse non serve
			double N[3] = { Axis[0] / L, Axis[1] / L, Axis[2] / L };
			double Ra = 0.0, Rb = 0.0;
			for (int I = 0; I < 3; ++I) { Ra += A.Half[I] * std::fabs(Dot(A.Axis[I], N)); Rb += B.Half[I] * std::fabs(Dot(B.Axis[I], N)); }
			const double Distance = Dot(D, N);
			const double Overlap = Ra + Rb - std::fabs(Distance);
			if (Overlap < 0.0) { return false; }
			if (Overlap < Best)
			{
				Best = Overlap;
				const double Sign = Distance < 0.0 ? -1.0 : 1.0;
				for (int I = 0; I < 3; ++I) { BestAxis[I] = N[I] * Sign; }
			}
			return true;
		};
		for (int I = 0; I < 3; ++I) { if (!TestAxis(A.Axis[I]) || !TestAxis(B.Axis[I])) { return false; } }
		for (int I = 0; I < 3; ++I)
		{
			for (int J = 0; J < 3; ++J)
			{
				double C[3];
				Cross(A.Axis[I], B.Axis[J], C);
				if (!TestAxis(C)) { return false; }
			}
		}
		for (int I = 0; I < 3; ++I) { Out.Normal[I] = BestAxis[I]; }
		Out.Depth = Best;
		// Il punto: a meta' fra il punto di A piu' vicino al centro di B e quello di B piu' vicino al centro di A.
		double OnA[3], OnB[3];
		ClosestOnBox(A, B.Center, OnA);
		ClosestOnBox(B, A.Center, OnB);
		Lerp(OnA, OnB, 0.5, Out.Point);
		return true;
	}

	/** Capsula contro capsula (e sfera, e sfera contro sfera). */
	inline bool OverlapCapsuleCapsule(const FWorldShape& A, const FWorldShape& B, FContact& Out)
	{
		using namespace CollisionDetail;
		double P1[3], Q1[3], P2[3], Q2[3], C1[3], C2[3];
		CapsuleEnds(A, P1, Q1);
		CapsuleEnds(B, P2, Q2);
		ClosestSegmentSegment(P1, Q1, P2, Q2, C1, C2);
		return RoundContact(C1, C2, A.Radius, B.Radius, A.Center, B.Center, Out);
	}

	/** Scatola contro capsula: il punto del segmento piu' vicino alla scatola (sezione aurea: la distanza e' convessa). */
	inline bool OverlapBoxCapsule(const FWorldShape& Box, const FWorldShape& Capsule, FContact& Out)
	{
		using namespace CollisionDetail;
		double P[3], Q[3];
		CapsuleEnds(Capsule, P, Q);
		const auto DistanceAt = [&](double T, double OnSegment[3], double OnBox[3])
		{
			Lerp(P, Q, T, OnSegment);
			ClosestOnBox(Box, OnSegment, OnBox);
			double D[3];
			Sub(OnSegment, OnBox, D);
			return Dot(D, D);
		};
		double Lo = 0.0, Hi = 1.0, S[3], B[3];
		const double Golden = 0.6180339887498949;
		for (int Iteration = 0; Iteration < 48; ++Iteration)
		{
			const double M1 = Hi - (Hi - Lo) * Golden, M2 = Lo + (Hi - Lo) * Golden;
			if (DistanceAt(M1, S, B) < DistanceAt(M2, S, B)) { Hi = M2; } else { Lo = M1; }
		}
		DistanceAt(0.5 * (Lo + Hi), S, B);
		// S dentro la scatola: distanza 0, la normale dai centri.
		return RoundContact(B, S, 0.0, Capsule.Radius, Box.Center, Capsule.Center, Out);
	}

	/** Due forme qualsiasi. La normale va da A verso B. */
	inline bool OverlapShapes(const FWorldShape& A, const FWorldShape& B, FContact& Out)
	{
		if (A.Type == EShapeType::Box && B.Type == EShapeType::Box) { return OverlapBoxBox(A, B, Out); }
		if (A.Type == EShapeType::Capsule && B.Type == EShapeType::Capsule) { return OverlapCapsuleCapsule(A, B, Out); }
		if (A.Type == EShapeType::Box) { return OverlapBoxCapsule(A, B, Out); }
		const bool bHit = OverlapBoxCapsule(B, A, Out);
		for (double& N : Out.Normal) { N = -N; }
		return bHit;
	}

	/**
	 * Il segmento P0-P1 contro una forma: il primo punto (il parametro in
	 * [0, 1]) e la normale della superficie li'. False se non la colpisce.
	 * Un segmento che parte dentro la colpisce a 0.
	 */
	inline bool SegmentShape(const FWorldShape& S, const double P0[3], const double P1[3], double& OutT, double OutNormal[3])
	{
		using namespace CollisionDetail;
		double Dir[3];
		Sub(P1, P0, Dir);
		if (S.Type == EShapeType::Box)
		{
			// Le lastre: nel sistema della scatola, l'intervallo dentro ogni coppia di facce.
			double Rel[3];
			Sub(P0, S.Center, Rel);
			double Enter = 0.0, Leave = 1.0;
			int EnterAxis = -1;
			double EnterSign = 0.0;
			for (int A = 0; A < 3; ++A)
			{
				const double O = Dot(Rel, S.Axis[A]), V = Dot(Dir, S.Axis[A]);
				if (std::fabs(V) < 1e-12)
				{
					if (std::fabs(O) > S.Half[A]) { return false; }
					continue;
				}
				double T1 = (-S.Half[A] - O) / V, T2 = (S.Half[A] - O) / V;
				double Sign = -1.0;
				if (T1 > T2) { std::swap(T1, T2); Sign = 1.0; }
				if (T1 > Enter) { Enter = T1; EnterAxis = A; EnterSign = Sign; }
				Leave = std::min(Leave, T2);
				if (Enter > Leave) { return false; }
			}
			OutT = Enter;
			for (int I = 0; I < 3; ++I) { OutNormal[I] = EnterAxis >= 0 ? S.Axis[EnterAxis][I] * EnterSign : -Dir[I]; }
			if (EnterAxis < 0)
			{
				const double L = Length(OutNormal);
				for (int I = 0; I < 3; ++I) { OutNormal[I] = L > 0.0 ? OutNormal[I] / L : 0.0; }
			}
			return true;
		}
		// La capsula: le due sfere degli estremi e il cilindro in mezzo; il primo che si incontra.
		double P[3], Q[3];
		CapsuleEnds(S, P, Q);
		double Best = 2.0, BestPoint[3] = { 0, 0, 0 }, BestCenter[3] = { 0, 0, 0 };
		const double R2 = S.Radius * S.Radius;
		const auto Sphere = [&](const double C[3])
		{
			double M[3];
			Sub(P0, C, M);
			const double A = Dot(Dir, Dir), B = Dot(M, Dir), Cc = Dot(M, M) - R2;
			if (Cc <= 0.0) { if (0.0 < Best) { Best = 0.0; for (int I = 0; I < 3; ++I) { BestPoint[I] = P0[I]; BestCenter[I] = C[I]; } } return; }
			const double Disc = B * B - A * Cc;
			if (A <= 0.0 || Disc < 0.0) { return; }
			const double T = (-B - std::sqrt(Disc)) / A;
			if (T >= 0.0 && T <= 1.0 && T < Best)
			{
				Best = T;
				for (int I = 0; I < 3; ++I) { BestPoint[I] = P0[I] + Dir[I] * T; BestCenter[I] = C[I]; }
			}
		};
		Sphere(P);
		Sphere(Q);
		if (S.Half[0] > 0.0)
		{
			// Il cilindro infinito attorno a PQ, tenuto dove la proiezione cade fra P e Q.
			double Axis[3], M[3];
			for (int I = 0; I < 3; ++I) { Axis[I] = S.Axis[0][I]; }
			Sub(P0, P, M);
			double DirPerp[3], MPerp[3];
			const double Dd = Dot(Dir, Axis), Md = Dot(M, Axis);
			for (int I = 0; I < 3; ++I) { DirPerp[I] = Dir[I] - Axis[I] * Dd; MPerp[I] = M[I] - Axis[I] * Md; }
			const double A = Dot(DirPerp, DirPerp), B = Dot(MPerp, DirPerp), C = Dot(MPerp, MPerp) - R2;
			const double Disc = B * B - A * C;
			if (A > 1e-12 && Disc >= 0.0)
			{
				const double T = (-B - std::sqrt(Disc)) / A;
				const double Along = Md + Dd * T;
				if (T >= 0.0 && T <= 1.0 && Along >= 0.0 && Along <= 2.0 * S.Half[0] && T < Best)
				{
					Best = T;
					for (int I = 0; I < 3; ++I) { BestPoint[I] = P0[I] + Dir[I] * T; BestCenter[I] = P[I] + Axis[I] * Along; }
				}
			}
			else if (C <= 0.0 && Md >= 0.0 && Md <= 2.0 * S.Half[0] && 0.0 < Best)
			{
				Best = 0.0;
				for (int I = 0; I < 3; ++I) { BestPoint[I] = P0[I]; BestCenter[I] = P[I] + Axis[I] * Md; }
			}
		}
		if (Best > 1.0) { return false; }
		OutT = Best;
		double N[3];
		Sub(BestPoint, BestCenter, N);
		const double L = Length(N);
		for (int I = 0; I < 3; ++I) { OutNormal[I] = L > 1e-9 ? N[I] / L : -Dir[I]; }
		return true;
	}

	// =========================================================================
	//  Le forme del modello: da sole, dal descrittore, nel mondo
	// =========================================================================

	/** Da sole: la scatola della geometria di ogni parte (almeno 10 cm per lato), nel sistema della parte. */
	inline FCollisionModel AutoCollisionShapes(const FModelRig& Rig)
	{
		FCollisionModel Out;
		for (size_t I = 0; I < Rig.Parts.size(); ++I)
		{
			const FRigPart& Part = Rig.Parts[I];
			if (!Part.bHasBounds || Part.TriangleCount() == 0) { continue; }
			FCollisionShape S;
			S.Name = Part.Name;
			S.Part = static_cast<int32_t>(I);
			S.Local = FAffine::Translation(0.5 * (Part.BoundsMin[0] + Part.BoundsMax[0]), 0.5 * (Part.BoundsMin[1] + Part.BoundsMax[1]),
				0.5 * (Part.BoundsMin[2] + Part.BoundsMax[2]));
			for (int K = 0; K < 3; ++K) { S.Half[K] = std::max(0.05, 0.5 * (Part.BoundsMax[K] - Part.BoundsMin[K])); }
			Out.Shapes.push_back(S);
		}
		return Out;
	}

	/** Le scatole della tabella dei modelli (centro e misure nell'attore, metri): le entita' senza modello da file. */
	inline FCollisionModel BoxCollisionShapes(const std::vector<std::array<double, 6>>& Boxes)
	{
		FCollisionModel Out;
		for (const std::array<double, 6>& B : Boxes)
		{
			FCollisionShape S;
			S.Name = "scatola";
			S.Local = FAffine::Translation(B[0], B[1], B[2]);
			for (int K = 0; K < 3; ++K) { S.Half[K] = std::max(0.05, 0.5 * B[3 + static_cast<size_t>(K)]); }
			Out.Shapes.push_back(S);
		}
		return Out;
	}

	/**
	 * La sezione "collision" del descrittore, con le coordinate del rig
	 * (avanti, destra, alto; metri; angoli di DIS):
	 *
	 *   "collision": {
	 *     "mass": 42000,
	 *     "auto": false,                    le scatole delle parti in piu' (default: si', se non ci sono forme)
	 *     "shapes": [
	 *       { "part": "scafo", "type": "box", "center": [0, 0, 1.2], "size": [7.5, 3.6, 2.0] },
	 *       { "part": "canna", "type": "capsule", "from": [1, 0, 1.9], "to": [5, 0, 1.9], "radius": 0.1 },
	 *       { "part": "torretta", "type": "sphere", "center": [0, 0, 1.9], "radius": 1.1 }
	 *     ]
	 *   }
	 *
	 * Le forme si portano nel sistema della loro parte (a riposo). False se
	 * la sezione non c'e'.
	 */
	inline bool ParseCollisionSection(const Json::FValue& Section, const FModelRig& Rig, FCollisionModel& Out)
	{
		Out = FCollisionModel{};
		if (!Section.IsObject()) { return false; }
		Out.bFromDescriptor = true;
		Out.MassKg = std::max(0.0, Section["mass"].NumberOr(0.0));
		const auto ReadPoint = [](const Json::FValue& V, double P[3])
		{
			if (!V.IsArray() || V.Size() != 3) { return false; }
			for (size_t I = 0; I < 3; ++I) { if (!V[I].IsNumber()) { return false; } P[I] = V[I].Number; }
			return true;
		};
		const Json::FValue& Shapes = Section["shapes"];
		const FRigState Rest = DefaultRigState(Rig);
		for (size_t I = 0; I < Shapes.Size(); ++I)
		{
			const Json::FValue& J = Shapes[I];
			const std::string Where = "collision.shapes[" + std::to_string(I) + "]";
			FCollisionShape S;
			const std::string PartName = J["part"].StringOr("root");
			S.Part = 0;
			{
				const std::string Wanted = LowerCaseCopy(PartName);
				bool bFound = Wanted == "root" || Wanted == "radice";
				for (size_t P = 0; P < Rig.Parts.size() && !bFound; ++P)
				{
					if (LowerCaseCopy(Rig.Parts[P].Name) == Wanted) { S.Part = static_cast<int32_t>(P); bFound = true; }
				}
				if (!bFound) { Out.Warnings.push_back(Where + ": la parte '" + PartName + "' non c'e' (la forma va nella radice)"); }
			}
			const std::string Type = J["type"].StringOr("box");
			S.Name = J["name"].StringOr(PartName);
			FAffine InRoot;
			if (Type == "box")
			{
				double C[3], Size[3];
				if (!ReadPoint(J["center"], C) || !ReadPoint(J["size"], Size)) { Out.Warnings.push_back(Where + ": una scatola vuole 'center' e 'size'"); continue; }
				InRoot = FAffine::Translation(C[0], C[1], C[2]) * ActorRotation(J["yaw"].NumberOr(0.0), J["pitch"].NumberOr(0.0), J["roll"].NumberOr(0.0));
				for (int K = 0; K < 3; ++K) { S.Half[K] = std::max(0.01, 0.5 * std::fabs(Size[K])); }
			}
			else if (Type == "sphere" || Type == "capsule")
			{
				S.Type = EShapeType::Capsule;
				S.Radius = J["radius"].NumberOr(0.0);
				if (!(S.Radius > 0.0)) { Out.Warnings.push_back(Where + ": manca 'radius'"); continue; }
				double C[3], From[3], To[3];
				if (Type == "sphere")
				{
					if (!ReadPoint(J["center"], C)) { Out.Warnings.push_back(Where + ": una sfera vuole 'center'"); continue; }
					InRoot = FAffine::Translation(C[0], C[1], C[2]);
					S.Half[0] = 0.0;
				}
				else
				{
					if (!ReadPoint(J["from"], From) || !ReadPoint(J["to"], To)) { Out.Warnings.push_back(Where + ": una capsula vuole 'from' e 'to'"); continue; }
					double Axis[3] = { To[0] - From[0], To[1] - From[1], To[2] - From[2] };
					const double L = CollisionDetail::Length(Axis);
					if (L < 1e-9) { Axis[0] = 1.0; Axis[1] = Axis[2] = 0.0; } else { for (double& A : Axis) { A /= L; } }
					// Due assi qualsiasi perpendicolari all'asse della capsula.
					double Other[3] = { 0, 0, 1 };
					if (std::fabs(Axis[2]) > 0.9) { Other[0] = 1.0; Other[2] = 0.0; }
					double Y[3], Z[3];
					CollisionDetail::Cross(Other, Axis, Y);
					const double Ly = CollisionDetail::Length(Y);
					for (double& V : Y) { V /= Ly; }
					CollisionDetail::Cross(Axis, Y, Z);
					const double Mid[3] = { 0.5 * (From[0] + To[0]), 0.5 * (From[1] + To[1]), 0.5 * (From[2] + To[2]) };
					InRoot = FAffine::FromColumns(Axis, Y, Z, Mid);
					S.Half[0] = 0.5 * L;
				}
			}
			else
			{
				Out.Warnings.push_back(Where + ": 'type' sconosciuto '" + Type + "' (box, sphere, capsule)");
				continue;
			}
			// Dalla radice al sistema della parte, a riposo: cosi' la forma segue la parte.
			S.Local = PartToRoot(Rig, Rest, S.Part).Inverse() * InRoot;
			Out.Shapes.push_back(S);
		}
		const bool bAuto = Section["auto"].IsBool() ? Section["auto"].Bool : Out.Shapes.empty();
		if (bAuto)
		{
			for (const FCollisionShape& S : AutoCollisionShapes(Rig).Shapes) { Out.Shapes.push_back(S); }
		}
		return true;
	}

	/**
	 * Le forme nel mondo. RootToWorld: dalla radice del modello (assi
	 * dell'attore, metri) all'ECEF. Senza rig (o senza stato) le parti stanno
	 * nella radice.
	 */
	inline std::vector<FWorldShape> PlaceShapes(const FCollisionModel& Model, const FModelRig* Rig, const FRigState* State, const FAffine& RootToWorld)
	{
		std::vector<FWorldShape> Placed;
		Placed.reserve(Model.Shapes.size());
		std::vector<FAffine> PartWorld;
		if (Rig && State)
		{
			PartWorld.resize(Rig->Parts.size());
			for (size_t P = 0; P < Rig->Parts.size(); ++P) { PartWorld[P] = RootToWorld * PartToRoot(*Rig, *State, static_cast<int32_t>(P)); }
		}
		for (const FCollisionShape& S : Model.Shapes)
		{
			const FAffine& Part = (S.Part >= 0 && static_cast<size_t>(S.Part) < PartWorld.size()) ? PartWorld[static_cast<size_t>(S.Part)] : RootToWorld;
			const FAffine M = Part * S.Local;
			FWorldShape W;
			W.Type = S.Type;
			W.Part = S.Part;
			for (int I = 0; I < 3; ++I) { W.Center[I] = M.T[I]; }
			// Gli assi (le colonne): normalizzati, e la scala (se la parte ne ha) passa alle misure.
			double Scale[3];
			for (int A = 0; A < 3; ++A)
			{
				const double Column[3] = { M.M[0][A], M.M[1][A], M.M[2][A] };
				Scale[A] = CollisionDetail::Length(Column);
				for (int I = 0; I < 3; ++I) { W.Axis[A][I] = Scale[A] > 1e-12 ? Column[I] / Scale[A] : (A == I ? 1.0 : 0.0); }
				W.Half[A] = S.Half[A] * Scale[A];
			}
			W.Radius = S.Radius * std::max({ Scale[1], Scale[2], 1e-12 });
			Placed.push_back(W);
		}
		return Placed;
	}

	/** La sfera che contiene tutte le forme (per la griglia). */
	inline void BoundingSphere(const std::vector<FWorldShape>& Shapes, double Center[3], double& Radius)
	{
		Center[0] = Center[1] = Center[2] = 0.0;
		Radius = 0.0;
		if (Shapes.empty()) { return; }
		for (const FWorldShape& S : Shapes) { for (int I = 0; I < 3; ++I) { Center[I] += S.Center[I] / static_cast<double>(Shapes.size()); } }
		for (const FWorldShape& S : Shapes)
		{
			double D[3];
			CollisionDetail::Sub(S.Center, Center, D);
			const double Reach = S.Type == EShapeType::Box ? CollisionDetail::Length(S.Half) : S.Half[0] + S.Radius;
			Radius = std::max(Radius, CollisionDetail::Length(D) + Reach);
		}
	}

	/**
	 * Chi e' vicino a chi: una griglia di celle (metri) sulle sfere. Le
	 * coppie (i < j) le cui sfere si toccano, ognuna una volta.
	 */
	inline std::vector<std::pair<int32_t, int32_t>> FindPairs(const std::vector<std::array<double, 4>>& Spheres, double CellM)
	{
		std::vector<std::pair<int32_t, int32_t>> Pairs;
		const double Cell = std::max(1.0, CellM);
		std::unordered_map<int64_t, std::vector<int32_t>> Grid;
		const auto Key = [](int64_t X, int64_t Y, int64_t Z) { return (X & 0x1FFFFF) | ((Y & 0x1FFFFF) << 21) | ((Z & 0x1FFFFF) << 42); };
		for (size_t I = 0; I < Spheres.size(); ++I)
		{
			const std::array<double, 4>& S = Spheres[I];
			int64_t Lo[3], Hi[3];
			for (int A = 0; A < 3; ++A)
			{
				Lo[A] = static_cast<int64_t>(std::floor((S[static_cast<size_t>(A)] - S[3]) / Cell));
				Hi[A] = static_cast<int64_t>(std::floor((S[static_cast<size_t>(A)] + S[3]) / Cell));
			}
			// Un'entita' enorme (una nave lunga 300 m in celle di 50) entra in tutte le sue celle; un limite per sicurezza.
			if ((Hi[0] - Lo[0] + 1) * (Hi[1] - Lo[1] + 1) * (Hi[2] - Lo[2] + 1) > 4096) { for (int A = 0; A < 3; ++A) { Hi[A] = Lo[A]; } }
			for (int64_t X = Lo[0]; X <= Hi[0]; ++X)
				for (int64_t Y = Lo[1]; Y <= Hi[1]; ++Y)
					for (int64_t Z = Lo[2]; Z <= Hi[2]; ++Z) { Grid[Key(X, Y, Z)].push_back(static_cast<int32_t>(I)); }
		}
		std::vector<int64_t> Seen;
		for (const auto& Entry : Grid)
		{
			const std::vector<int32_t>& In = Entry.second;
			for (size_t A = 0; A < In.size(); ++A)
			{
				for (size_t B = A + 1; B < In.size(); ++B)
				{
					const int32_t I = std::min(In[A], In[B]), J = std::max(In[A], In[B]);
					if (I == J) { continue; }
					const std::array<double, 4>& P = Spheres[static_cast<size_t>(I)];
					const std::array<double, 4>& Q = Spheres[static_cast<size_t>(J)];
					const double D[3] = { P[0] - Q[0], P[1] - Q[1], P[2] - Q[2] };
					if (D[0] * D[0] + D[1] * D[1] + D[2] * D[2] > (P[3] + Q[3]) * (P[3] + Q[3])) { continue; }
					Seen.push_back((static_cast<int64_t>(I) << 32) | static_cast<int64_t>(J));
				}
			}
		}
		std::sort(Seen.begin(), Seen.end());
		Seen.erase(std::unique(Seen.begin(), Seen.end()), Seen.end());
		for (const int64_t S : Seen) { Pairs.emplace_back(static_cast<int32_t>(S >> 32), static_cast<int32_t>(S & 0xFFFFFFFF)); }
		return Pairs;
	}

	/** Le forme di due entita' si toccano? Il contatto piu' profondo, e le parti. */
	inline bool OverlapEntities(const std::vector<FWorldShape>& A, const std::vector<FWorldShape>& B, FContact& Out, int32_t& OutPartA, int32_t& OutPartB)
	{
		bool bHit = false;
		for (const FWorldShape& SA : A)
		{
			for (const FWorldShape& SB : B)
			{
				FContact C;
				if (!OverlapShapes(SA, SB, C)) { continue; }
				if (!bHit || C.Depth > Out.Depth) { Out = C; OutPartA = SA.Part; OutPartB = SB.Part; }
				bHit = true;
			}
		}
		return bHit;
	}

	/** Il primo punto di un segmento contro le forme di un'entita'. */
	inline bool SegmentEntity(const std::vector<FWorldShape>& Shapes, const double P0[3], const double P1[3], double& OutT, double OutNormal[3], int32_t& OutPart)
	{
		bool bHit = false;
		for (const FWorldShape& S : Shapes)
		{
			double T = 0.0, N[3];
			if (!SegmentShape(S, P0, P1, T, N)) { continue; }
			if (!bHit || T < OutT) { OutT = T; for (int I = 0; I < 3; ++I) { OutNormal[I] = N[I]; } OutPart = S.Part; }
			bHit = true;
		}
		return bHit;
	}

	/**
	 * La massa di serie per l'energia degli urti (kg), per tipo e dominio di
	 * DIS, scalata con il cubo della grandezza: un'auto di 4,5 m 1500 kg, un
	 * aereo di 15 m 12 t, una nave di 50 m 1000 t, una persona 80 kg, una
	 * munizione di 3 m 100 kg.
	 */
	inline double DefaultMassKg(uint8_t Kind, uint8_t Domain, double ExtentM)
	{
		double Mass = 1500.0, Reference = 4.5;
		if (Kind == 3) { Mass = 80.0; Reference = 1.8; }
		else if (Kind == 2) { Mass = 100.0; Reference = 3.0; }
		else if (Kind == 1 && Domain == 2) { Mass = 12000.0; Reference = 15.0; }
		else if (Kind == 1 && (Domain == 3 || Domain == 4)) { Mass = 1.0e6; Reference = 50.0; }
		const double Scale = ExtentM > 0.1 ? ExtentM / Reference : 1.0;
		return Mass * Scale * Scale * Scale;
	}

	/**
	 * L'energia di un urto (J): quella che si perde se i due corpi, dopo,
	 * vanno insieme lungo la normale: 1/2 mu v_n^2, con mu = mA mB / (mA + mB).
	 * Una massa 0 vale infinita (il terreno).
	 */
	inline double ImpactEnergyJ(double MassA, double MassB, double NormalSpeed)
	{
		const double Mu = MassA <= 0.0 ? MassB : (MassB <= 0.0 ? MassA : MassA * MassB / (MassA + MassB));
		return 0.5 * Mu * NormalSpeed * NormalSpeed;
	}

	/**
	 * Gli eventi: si dice quando due cose COMINCIANO a toccarsi, non a ogni
	 * frame finche' si toccano. Le chiavi sono quelle che il chiamante vuole
	 * (le due entita', o un'entita' e il terreno).
	 */
	class FContactTracker
	{
	public:
		/** Le coppie che si toccano adesso; ritorna quelle nuove. */
		std::vector<std::pair<uint64_t, uint64_t>> Update(std::vector<std::pair<uint64_t, uint64_t>> Touching)
		{
			for (std::pair<uint64_t, uint64_t>& P : Touching) { if (P.first > P.second) { std::swap(P.first, P.second); } }
			std::sort(Touching.begin(), Touching.end());
			Touching.erase(std::unique(Touching.begin(), Touching.end()), Touching.end());
			std::vector<std::pair<uint64_t, uint64_t>> New;
			std::set_difference(Touching.begin(), Touching.end(), Previous.begin(), Previous.end(), std::back_inserter(New));
			Previous = std::move(Touching);
			return New;
		}
		void Clear() { Previous.clear(); }
		size_t Count() const { return Previous.size(); }

	private:
		std::vector<std::pair<uint64_t, uint64_t>> Previous;
	};
}
