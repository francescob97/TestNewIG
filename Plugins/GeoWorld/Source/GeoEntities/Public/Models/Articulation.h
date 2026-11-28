// =============================================================================
//  Articulation.h -- Le parti che si muovono: assi, convenzioni, catenarie.
//  STRATO: C++ PURO.
//
//  Una parte si muove per una di quattro ragioni (docs/modelli-design.md,
//  sezione 6): il PROTOCOLLO (i parametri articolati di DIS, l'Articulated
//  Part Control di CIGI), una CURVA (il carrello che scende), una regola
//  PROCEDURALE (il rotore che gira, la ruota che rotola), un FILE di
//  animazione (glTF, M2). Tutte finiscono nella stessa cosa: una posa della
//  parte, sei numeri.
//
//  LA CONVENZIONE di questo file e' quella di DIS e CIGI, degli aerei:
//
//      imbardata  positiva a DESTRA (il muso verso destra, visto dall'alto)
//      beccheggio positivo in SU (il muso, o la canna, che sale)
//      rollio     positivo con l'ala DESTRA in giu'
//      x, y, z    avanti, destra, ALTO (metri; l'alto come l'attore)
//
//  Gli angoli dei DOF di OpenFlight sono MATEMATICI (l'imbardata positiva
//  gira a sinistra, sezione 4): la conversione e' qui, in un punto solo
//  (PoseToDof), e un test la fissa. Una parte che non e' un DOF (un nodo
//  nominato nel descrittore, un nodo di glTF) si muove attorno a un PERNO,
//  negli assi dell'attore (PoseMotion).
//
//  E la CATENARIA: un cavo fra due punti (linee elettriche, cavi di traino)
//  pende come z = a cosh(x / a). Dati gli estremi e la lunghezza (o la
//  freccia), il parametro a si trova con Newton.
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "Models/ModelData.h"

namespace GeoWorld::Models
{
	/** Un asse di moto, nella convenzione di DIS e CIGI (vedi in testa). */
	enum class EMotion : uint8_t { Yaw = 0, Pitch = 1, Roll = 2, X = 3, Y = 4, Z = 5 };

	constexpr int MotionCount = 6;

	inline const char* MotionName(EMotion Motion)
	{
		static const char* Names[MotionCount] = { "yaw", "pitch", "roll", "x", "y", "z" };
		return Names[static_cast<int>(Motion)];
	}

	/** "yaw", "pitch", "roll", "x", "y", "z" (e in italiano: imbardata, beccheggio, rollio). */
	inline bool ParseMotion(const std::string& Text, EMotion& Out)
	{
		static const std::pair<const char*, EMotion> Names[] = {
			{ "yaw", EMotion::Yaw }, { "pitch", EMotion::Pitch }, { "roll", EMotion::Roll },
			{ "x", EMotion::X }, { "y", EMotion::Y }, { "z", EMotion::Z },
			{ "imbardata", EMotion::Yaw }, { "beccheggio", EMotion::Pitch }, { "rollio", EMotion::Roll },
			{ "azimuth", EMotion::Yaw }, { "elevation", EMotion::Pitch }, { "rotation", EMotion::Roll } };
		for (const auto& Pair : Names) { if (Text == Pair.first) { Out = Pair.second; return true; } }
		return false;
	}

	inline bool IsAngle(EMotion Motion) { return static_cast<int>(Motion) < 3; }

	/** La posa di una parte: gradi (imbardata, beccheggio, rollio) e metri (x, y, z), convenzione di DIS. */
	struct FPartPose
	{
		double Value[MotionCount] = { 0, 0, 0, 0, 0, 0 };

		double& operator[](EMotion Motion) { return Value[static_cast<int>(Motion)]; }
		double operator[](EMotion Motion) const { return Value[static_cast<int>(Motion)]; }

		bool IsZero() const
		{
			for (const double V : Value) { if (V != 0.0) { return false; } }
			return true;
		}
	};

	constexpr double DegreesToRadians = 3.14159265358979323846 / 180.0;

	/**
	 * La rotazione negli assi dell'ATTORE (X avanti, Y destra, Z alto,
	 * sinistrorso) con gli angoli di DIS: prima l'imbardata, poi il
	 * beccheggio, poi il rollio, attorno agli assi che si muovono.
	 *
	 * Negli assi sinistrorsi dell'attore una rotazione "matematica" attorno a
	 * +Z porta l'avanti verso +Y, cioe' a destra: e' gia' l'imbardata di DIS.
	 * Il beccheggio in su e il rollio a destra sono invece i negativi delle
	 * rotazioni attorno a +Y e +X.
	 */
	inline FAffine ActorRotation(double YawDeg, double PitchDeg, double RollDeg)
	{
		return FAffine::Rotation(2, YawDeg * DegreesToRadians)
			* FAffine::Rotation(1, -PitchDeg * DegreesToRadians)
			* FAffine::Rotation(0, -RollDeg * DegreesToRadians);
	}

	/**
	 * Il moto di una parte che non e' un DOF: attorno al perno (nel sistema
	 * della parte, assi dell'attore, metri), poi spostata di x, y, z.
	 */
	inline FAffine PoseMotion(const FPartPose& Pose, const double Pivot[3])
	{
		return FAffine::Translation(Pivot[0] + Pose[EMotion::X], Pivot[1] + Pose[EMotion::Y], Pivot[2] + Pose[EMotion::Z])
			* ActorRotation(Pose[EMotion::Yaw], Pose[EMotion::Pitch], Pose[EMotion::Roll])
			* FAffine::Translation(-Pivot[0], -Pivot[1], -Pivot[2]);
	}

	/**
	 * Da una posa (DIS) ai valori di un DOF di OpenFlight, che si sommano a
	 * quelli di partenza. Gli assi di un DOF di solito sono quelli del
	 * modello (x destra, y avanti, z alto): l'imbardata cambia di segno (gli
	 * angoli di OpenFlight sono matematici), beccheggio e rollio no (sono gia'
	 * "su" e "ala destra giu'"); x avanti va sull'asse y del DOF, y destra
	 * sull'asse x.
	 */
	inline void PoseToDof(const FPartPose& Pose, FDofValues& InOut)
	{
		InOut.Rotate[2] += -Pose[EMotion::Yaw];
		InOut.Rotate[0] += Pose[EMotion::Pitch];
		InOut.Rotate[1] += Pose[EMotion::Roll];
		InOut.Translate[1] += Pose[EMotion::X];
		InOut.Translate[0] += Pose[EMotion::Y];
		InOut.Translate[2] += Pose[EMotion::Z];
	}

	// =========================================================================
	//  Le curve nostre (il carrello, un portellone): chiavi (tempo, valore)
	// =========================================================================

	enum class ECurveInterpolation : uint8_t { Step, Linear, Smooth };

	struct FScalarCurve
	{
		/** (secondi, valore), in ordine di tempo. */
		std::vector<std::pair<double, double>> Keys;
		ECurveInterpolation Interpolation = ECurveInterpolation::Linear;

		double Duration() const { return Keys.empty() ? 0.0 : Keys.back().first; }

		/**
		 * Il valore a quel tempo. Smooth: Catmull-Rom (le tangenti dalle chiavi
		 * vicine: la curva passa per tutte le chiavi, senza spigoli), con
		 * tangente nulla agli estremi (parte e arriva fermo, come un carrello).
		 */
		double Sample(double Time) const
		{
			if (Keys.empty()) { return 0.0; }
			if (Time <= Keys.front().first || Keys.size() == 1) { return Keys.front().second; }
			if (Time >= Keys.back().first) { return Keys.back().second; }
			size_t K = 0;
			while (K + 1 < Keys.size() && Keys[K + 1].first <= Time) { ++K; }
			const double T0 = Keys[K].first, T1 = Keys[K + 1].first;
			const double V0 = Keys[K].second, V1 = Keys[K + 1].second;
			const double U = T1 > T0 ? (Time - T0) / (T1 - T0) : 0.0;
			if (Interpolation == ECurveInterpolation::Step) { return V0; }
			if (Interpolation == ECurveInterpolation::Linear) { return V0 + (V1 - V0) * U; }
			const double Span = T1 - T0;
			const auto Slope = [&](size_t I)
			{
				if (I == 0 || I + 1 >= Keys.size()) { return 0.0; }
				const double Dt = Keys[I + 1].first - Keys[I - 1].first;
				return Dt > 0.0 ? (Keys[I + 1].second - Keys[I - 1].second) / Dt : 0.0;
			};
			const double M0 = Slope(K) * Span, M1 = Slope(K + 1) * Span;
			const double U2 = U * U, U3 = U2 * U;
			return (2 * U3 - 3 * U2 + 1) * V0 + (U3 - 2 * U2 + U) * M0 + (-2 * U3 + 3 * U2) * V1 + (U3 - U2) * M1;
		}
	};

	// =========================================================================
	//  Le sequenze di OpenFlight: quale fotogramma, a che tempo
	// =========================================================================

	/**
	 * Il fotogramma di una sequenza (un gruppo animato di OpenFlight) dopo
	 * Time secondi. La durata di un giro (LoopDuration) si divide fra i
	 * fotogrammi; l'ultimo puo' durare diversamente (LastFrameDuration, se
	 * > 0). Swing: avanti e poi indietro. LoopCount: quanti giri (0: per
	 * sempre); finiti i giri resta sull'ultimo fotogramma.
	 */
	inline int32_t SequenceFrame(int32_t Frames, double LoopDuration, double LastFrameDuration, int32_t LoopCount, bool bSwing, double Time)
	{
		if (Frames <= 1 || LoopDuration <= 0.0 || Time <= 0.0) { return 0; }
		const double Last = (LastFrameDuration > 0.0 && LastFrameDuration < LoopDuration) ? LastFrameDuration : LoopDuration / Frames;
		const double Each = Frames > 1 ? (LoopDuration - Last) / (Frames - 1) : LoopDuration;
		// Un "giro" con lo swing e' andata e ritorno.
		const double Cycle = bSwing ? 2.0 * LoopDuration : LoopDuration;
		const double Loops = Time / Cycle;
		if (LoopCount > 0 && Loops >= LoopCount) { return bSwing ? 0 : Frames - 1; }
		double T = std::fmod(Time, Cycle);
		bool bBack = false;
		if (bSwing && T >= LoopDuration) { T -= LoopDuration; bBack = true; }
		int32_t Frame = Each > 0.0 ? static_cast<int32_t>(T / Each) : Frames - 1;
		Frame = std::min(Frame, Frames - 1);
		return bBack ? Frames - 1 - Frame : Frame;
	}

	// =========================================================================
	//  La catenaria
	// =========================================================================

	/**
	 * I punti di un cavo fra A e B (metri, Z in alto), lungo Length (> della
	 * distanza: un cavo piu' corto non pende, resta dritto e teso). Il cavo
	 * sta nel piano verticale che contiene A e B: nel piano, con s la
	 * distanza orizzontale da A e h il dislivello, la curva e'
	 *
	 *     z(s) = zA + a (cosh((s - s0) / a) - cosh(-s0 / a))
	 *
	 * con a (tensione orizzontale / peso al metro) da Newton su
	 *     2 a sinh(L / 2a) = sqrt(Length^2 - h^2)       (L = distanza orizzontale)
	 * e s0 (dove sta il punto piu' basso) dal dislivello.
	 */
	inline std::vector<std::array<double, 3>> CatenaryPoints(const double A[3], const double B[3], double Length, int32_t Segments)
	{
		std::vector<std::array<double, 3>> Points;
		Segments = std::max(1, Segments);
		const double Dx = B[0] - A[0], Dy = B[1] - A[1], H = B[2] - A[2];
		const double L = std::sqrt(Dx * Dx + Dy * Dy);
		const double Chord = std::sqrt(L * L + H * H);
		const auto Straight = [&]()
		{
			for (int32_t I = 0; I <= Segments; ++I)
			{
				const double U = static_cast<double>(I) / Segments;
				Points.push_back({ A[0] + Dx * U, A[1] + Dy * U, A[2] + H * U });
			}
			return Points;
		};
		if (L < 1e-6 || Length <= Chord * (1.0 + 1e-9)) { return Straight(); }
		// 2 a sinh(L / 2a) = R, con R = sqrt(Length^2 - h^2) > L. Si risolve in x = L / 2a:
		// sinh(x) / x = R / L. Newton da una partenza buona (per R/L grande cresce come log).
		const double Ratio = std::sqrt(Length * Length - H * H) / L;
		double X = Ratio < 3.0 ? std::sqrt(6.0 * (Ratio - 1.0)) : std::log(2.0 * Ratio) + std::log(std::log(2.0 * Ratio) + 1.0);
		for (int Iteration = 0; Iteration < 60; ++Iteration)
		{
			const double F = std::sinh(X) / X - Ratio;
			const double Df = (std::cosh(X) * X - std::sinh(X)) / (X * X);
			const double Step = F / Df;
			X = std::max(1e-9, X - Step);
			if (std::fabs(Step) < 1e-14 * std::max(1.0, X)) { break; }
		}
		const double Param = L / (2.0 * X);
		// Il punto basso: z(L) - z(0) = H  ->  a [cosh((L - s0)/a) - cosh(s0/a)] = H.
		// Con la forma chiusa: s0 = L/2 - a * asinh(H / (2 a sinh(L / 2a))).
		const double S0 = 0.5 * L - Param * std::asinh(H / (2.0 * Param * std::sinh(L / (2.0 * Param))));
		const double Z0 = std::cosh(-S0 / Param);
		for (int32_t I = 0; I <= Segments; ++I)
		{
			const double U = static_cast<double>(I) / Segments;
			const double S = L * U;
			const double Z = A[2] + Param * (std::cosh((S - S0) / Param) - Z0);
			Points.push_back({ A[0] + Dx * U, A[1] + Dy * U, Z });
		}
		Points.back() = { B[0], B[1], B[2] };
		return Points;
	}

	/** La lunghezza di un cavo fra due punti alla stessa quota, distanti Span, con la freccia Sag (metri). */
	inline double CatenaryLengthFromSag(double Span, double Sag)
	{
		if (Span <= 0.0 || Sag <= 0.0) { return Span; }
		// Sag = a (cosh(Span / 2a) - 1): Newton su a, poi Length = 2 a sinh(Span / 2a).
		double Param = Span * Span / (8.0 * Sag);   // la parabola, come partenza
		for (int Iteration = 0; Iteration < 60; ++Iteration)
		{
			const double U = Span / (2.0 * Param);
			const double F = Param * (std::cosh(U) - 1.0) - Sag;
			const double Df = (std::cosh(U) - 1.0) - U * std::sinh(U);
			const double Step = F / Df;
			Param = std::max(1e-6, Param - Step);
			if (std::fabs(Step) < 1e-12 * Param) { break; }
		}
		return 2.0 * Param * std::sinh(Span / (2.0 * Param));
	}
}
