// =============================================================================
//  DisPublisher.h -- Pubblicare una NOSTRA entita' in DIS. STRATO: C++ PURO.
//
//  La direzione di uscita (docs/fase7-design.md, sezione 8): GeoWorld manda
//  in rete lo stato di qualcosa che possiede lui (la camera, un velivolo
//  pilotato), perche' gli altri simulatori lo vedano.
//
//  In DIS non si manda lo stato a ogni frame. Si manda quando chi ascolta
//  sbaglierebbe troppo: ognuno estrapola con l'algoritmo che dichiariamo, e
//  noi facciamo la STESSA estrapolazione dell'ultimo stato mandato. Quando la
//  verita' se ne allontana piu' di una soglia (1 m, 3 gradi), o sono passati
//  5 s (il battito), si manda uno stato nuovo. Un'auto dritta a velocita'
//  costante: una PDU ogni 5 s. Una virata: una PDU ogni qualche decimo.
//
//  FMotionEstimator: la camera non ha una velocita', ha solo posizioni frame
//  dopo frame. La si ricava (differenze smussate), con le velocita' angolari
//  del corpo.
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "Dis/DisPdu.h"
#include "Dis/DisTranslator.h"
#include "Entities/DeadReckoning.h"
#include "Entities/EntityFrames.h"

namespace GeoWorld::Dis
{
	/**
	 * Velocita' e velocita' angolari da pose successive. Lo smussamento e' un
	 * filtro esponenziale con costante di tempo SmoothingSeconds: abbastanza
	 * per togliere il tremolio dei frame, poco per non arrivare in ritardo.
	 */
	class FMotionEstimator
	{
	public:
		double SmoothingSeconds = 0.15;

		void Reset() { bHave = false; Velocity = FEcef{}; AngularVelocity = FEcef{}; }

		/** Una posa nuova al tempo Seconds (nostro). Ritorna lo stato stimato. */
		Entities::FEntityState Update(const FEcef& Position, const FQuatD& Orientation, double Seconds)
		{
			Entities::FEntityState S;
			S.Position = Position;
			S.Orientation = Orientation;
			S.Time = Seconds;
			if (bHave)
			{
				const double Dt = Seconds - LastTime;
				if (Dt > 1.0e-4 && Dt < 1.0)
				{
					const double Blend = 1.0 - std::exp(-Dt / std::max(SmoothingSeconds, 1.0e-3));
					const FEcef RawVelocity = (Position - LastPosition) * (1.0 / Dt);
					// La rotazione fra le due pose, negli assi del corpo: q_old^-1 q_new.
					const FQuatD Delta = (LastOrientation.Conjugate() * Orientation).Normalized();
					const double Sign = Delta.W < 0.0 ? -1.0 : 1.0;
					const FEcef Axis{ Delta.X * Sign, Delta.Y * Sign, Delta.Z * Sign };
					const double SinHalf = Axis.Length();
					const double Angle = 2.0 * std::atan2(SinHalf, std::fabs(Delta.W));
					const FEcef RawRates = SinHalf > 1.0e-12 ? Axis * (Angle / (SinHalf * Dt)) : FEcef{};
					const FEcef OldVelocity = Velocity;
					Velocity = Velocity + (RawVelocity - Velocity) * Blend;
					AngularVelocity = AngularVelocity + (RawRates - AngularVelocity) * Blend;
					Acceleration = Acceleration + (((Velocity - OldVelocity) * (1.0 / Dt)) - Acceleration) * Blend;
				}
				else if (Dt >= 1.0)
				{
					// Un salto (pausa, teletrasporto): si riparte da fermi.
					Velocity = FEcef{};
					AngularVelocity = FEcef{};
					Acceleration = FEcef{};
				}
			}
			bHave = true;
			LastPosition = Position;
			LastOrientation = Orientation;
			LastTime = Seconds;
			S.Velocity = Velocity;
			S.AngularVelocity = AngularVelocity;
			S.Acceleration = Acceleration;
			return S;
		}

	private:
		bool bHave = false;
		FEcef LastPosition;
		FQuatD LastOrientation;
		double LastTime = 0.0;
		FEcef Velocity, AngularVelocity, Acceleration;
	};

	class FPublisher
	{
	public:
		struct FSettings
		{
			FEntityId Id{ 1, 3001, 1 };
			FEntityKind Kind;
			uint8_t Force = 1;
			std::string Marking = "GEOWORLD";
			uint8_t Exercise = 1;
			uint8_t Version = 7;
			Entities::EDeadReckoning Algorithm = Entities::EDeadReckoning::FPW;
			double PositionThresholdM = 1.0;
			double OrientationThresholdRad = 3.0 * Core::DegToRad;
			double HeartbeatSeconds = 5.0;
		};

		FPublisher() = default;
		explicit FPublisher(const FSettings& InSettings) : Settings(InSettings) {}

		FSettings& GetSettings() { return Settings; }
		const FSettings& GetSettings() const { return Settings; }
		uint64_t Sent() const { return SentCount; }
		/** Perche' e' partita l'ultima: "prima", "battito", "posizione", "assetto", "aspetto", "a richiesta". */
		const char* LastReason() const { return Reason; }

		/** Alla prossima Update si manda comunque (un comando, un cambio di impostazioni). */
		void ForceNext() { bForce = true; }

		/**
		 * La verita' adesso (Truth.Time: il tempo nostro). Se chi ascolta
		 * sbaglierebbe troppo, scrive la PDU in Out e ritorna vero.
		 * SecondsInHour e bAbsolute fanno il timestamp (l'ora UTC, se la si ha).
		 */
		bool Update(const Entities::FEntityState& Truth, uint32_t AppearanceBits, double SecondsInHour, bool bAbsolute, std::vector<uint8_t>& Out)
		{
			if (!Decide(Truth, AppearanceBits)) { return false; }
			WriteEntityState(Out, Build(Truth, AppearanceBits, SecondsInHour, bAbsolute));
			return true;
		}

		/**
		 * Solo la decisione (la usa anche HLA, che manda attributi e non PDU):
		 * vero se chi ascolta sbaglierebbe troppo, e allora Truth diventa
		 * l'ultimo stato mandato.
		 */
		bool Decide(const Entities::FEntityState& Truth, uint32_t AppearanceBits)
		{
			const char* Why = nullptr;
			if (!bSent) { Why = "prima"; }
			else if (bForce) { Why = "a richiesta"; }
			else if (AppearanceBits != LastAppearance) { Why = "aspetto"; }
			else if (Truth.Time - LastSent.Time >= Settings.HeartbeatSeconds) { Why = "battito"; }
			else
			{
				const Entities::FEntityState Predicted = Entities::Extrapolate(LastSent, Settings.Algorithm, Truth.Time - LastSent.Time);
				if ((Predicted.Position - Truth.Position).Length() > Settings.PositionThresholdM) { Why = "posizione"; }
				else if ((Predicted.Orientation.Conjugate() * Truth.Orientation).AngleRad() > Settings.OrientationThresholdRad) { Why = "assetto"; }
			}
			if (!Why) { return false; }
			Reason = Why;
			bForce = false;
			bSent = true;
			LastSent = Truth;
			LastAppearance = AppearanceBits;
			++SentCount;
			return true;
		}

		/** La PDU di uno stato (anche per i test). */
		FEntityStatePdu Build(const Entities::FEntityState& Truth, uint32_t AppearanceBits, double SecondsInHour, bool bAbsolute) const
		{
			FEntityStatePdu E;
			E.Header.Version = Settings.Version;
			E.Header.Exercise = Settings.Exercise;
			E.Header.Timestamp = MakeTimestamp(SecondsInHour, bAbsolute);
			E.Id = Settings.Id;
			E.Force = Settings.Force;
			E.Kind = Settings.Kind;
			for (int I = 0; I < 3; ++I) { E.Location[I] = I == 0 ? Truth.Position.X : I == 1 ? Truth.Position.Y : Truth.Position.Z; }
			E.Velocity[0] = static_cast<float>(Truth.Velocity.X);
			E.Velocity[1] = static_cast<float>(Truth.Velocity.Y);
			E.Velocity[2] = static_cast<float>(Truth.Velocity.Z);
			const Entities::FEuler Angles = Entities::DisEulerFromOrientation(Truth.Orientation);
			E.Orientation[0] = static_cast<float>(Angles.Yaw);
			E.Orientation[1] = static_cast<float>(Angles.Pitch);
			E.Orientation[2] = static_cast<float>(Angles.Roll);
			E.Appearance = AppearanceBits;
			E.DeadReckoning.Algorithm = static_cast<uint8_t>(Settings.Algorithm);
			const FEcef Acceleration = DisAcceleration(Settings.Algorithm, Truth.Acceleration, Truth.Velocity, Truth.Orientation, Truth.AngularVelocity);
			E.DeadReckoning.Acceleration[0] = static_cast<float>(Acceleration.X);
			E.DeadReckoning.Acceleration[1] = static_cast<float>(Acceleration.Y);
			E.DeadReckoning.Acceleration[2] = static_cast<float>(Acceleration.Z);
			E.DeadReckoning.AngularVelocity[0] = static_cast<float>(Truth.AngularVelocity.X);
			E.DeadReckoning.AngularVelocity[1] = static_cast<float>(Truth.AngularVelocity.Y);
			E.DeadReckoning.AngularVelocity[2] = static_cast<float>(Truth.AngularVelocity.Z);
			E.Marking = Settings.Marking.substr(0, 11);
			return E;
		}

	private:
		FSettings Settings;
		bool bSent = false;
		bool bForce = false;
		Entities::FEntityState LastSent;
		uint32_t LastAppearance = 0;
		uint64_t SentCount = 0;
		const char* Reason = "";
	};
}
