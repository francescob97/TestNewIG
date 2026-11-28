// =============================================================================
//  Effects.h -- Fumo, fuoco, polvere, detriti. STRATO: C++ PURO.
//
//  Gli SBUFFI: un emettitore fa nascere sbuffi a un ritmo; ogni sbuffo sale
//  (il fumo e' caldo), si allarga, segue il vento sempre di piu' e svanisce
//  alla fine della sua vita. In Unreal ogni sbuffo e' una sfera traslucida con
//  i bordi morbidi (M_GeoEffect). Pochi sbuffi grandi bastano per una
//  colonna di fumo vista da centinaia di metri. Il fumo, il fuoco del danno
//  (M6); lo scarico, la polvere, le scie (M7) sono lo stesso emettitore con
//  altri numeri.
//
//  I DETRITI: una parte che vola via (la torretta di un carro distrutto) e'
//  un sasso con la gravita', che rimbalza sul terreno perdendo velocita' e
//  si ferma.
//
//  Tutto nel mondo ECEF (metri): "nessuna posizione Unreal si conserva"
//  (fase 7), il rebase non tocca niente. L'alto e' quello geodetico del
//  posto, passato da chi chiama.
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace GeoWorld::Models
{
	struct FPuffSettings
	{
		/** Sbuffi al secondo, e quanto vive ognuno (s). */
		double Rate = 4.0;
		double Life = 6.0;
		/** Il diametro alla nascita e alla fine (m). */
		double StartSize = 1.0;
		double EndSize = 6.0;
		/** La salita (m/s, lungo l'alto) e lo sparpaglio (m/s, a caso). */
		double Rise = 3.0;
		double Spread = 0.6;
		/** Quanto segue il vento: 0 alla nascita, questo alla fine. */
		double WindFollow = 1.0;
		/** L'opacita' massima, il colore (lineare), la luce propria (il fuoco). */
		double Opacity = 0.5;
		double Colour[3] = { 0.12, 0.12, 0.12 };
		double Glow = 0.0;
	};

	/** Il fumo di un incendio: Amount 0..1 (sottile .. fitto), Scale la grandezza dell'entita' (m). */
	inline FPuffSettings SmokeSettings(double Amount, double Scale)
	{
		FPuffSettings S;
		const double A = std::clamp(Amount, 0.0, 1.0), L = std::clamp(Scale / 5.0, 0.4, 6.0);
		S.Rate = 1.5 + 4.0 * A;
		S.Life = 8.0 + 6.0 * A;
		S.StartSize = 1.0 * L;
		S.EndSize = (5.0 + 7.0 * A) * L;
		S.Rise = 2.0 + 2.0 * A;
		S.Spread = 0.5 * L;
		S.Opacity = 0.25 + 0.4 * A;
		const double Grey = 0.18 - 0.12 * A;  // fitto: nero
		S.Colour[0] = S.Colour[1] = S.Colour[2] = Grey;
		return S;
	}

	/** Le fiamme: sbuffi piccoli, veloci, arancio, con la luce propria. */
	inline FPuffSettings FireSettings(double Scale)
	{
		FPuffSettings S;
		const double L = std::clamp(Scale / 5.0, 0.4, 6.0);
		S.Rate = 10.0;
		S.Life = 0.9;
		S.StartSize = 1.2 * L;
		S.EndSize = 0.4 * L;
		S.Rise = 3.5;
		S.Spread = 0.6 * L;
		S.WindFollow = 0.3;
		S.Opacity = 0.8;
		S.Colour[0] = 1.0; S.Colour[1] = 0.35; S.Colour[2] = 0.05;
		S.Glow = 20.0;
		return S;
	}

	/** Lo scarico di un motore acceso: sbuffi piccoli, grigio chiaro, quasi trasparenti. */
	inline FPuffSettings ExhaustSettings(double Scale)
	{
		FPuffSettings S;
		const double L = std::clamp(Scale / 5.0, 0.3, 4.0);
		S.Rate = 6.0;
		S.Life = 2.5;
		S.StartSize = 0.25 * L;
		S.EndSize = 1.6 * L;
		S.Rise = 0.6;
		S.Spread = 0.3;
		S.Opacity = 0.12;
		S.Colour[0] = S.Colour[1] = S.Colour[2] = 0.45;
		return S;
	}

	/**
	 * La polvere dietro un mezzo che corre (Speed m/s), meno se il suolo e'
	 * bagnato (Wetness 0..1): niente sotto i 4 m/s o sul bagnato fradicio.
	 * Bassa, larga, color terra.
	 */
	inline FPuffSettings DustSettings(double Speed, double Scale, double Wetness)
	{
		FPuffSettings S;
		const double Amount = std::clamp((std::fabs(Speed) - 4.0) / 15.0, 0.0, 1.0) * (1.0 - std::clamp(Wetness, 0.0, 1.0));
		const double L = std::clamp(Scale / 5.0, 0.3, 4.0);
		S.Rate = 8.0 * Amount;
		S.Life = 4.0;
		S.StartSize = 1.0 * L;
		S.EndSize = 5.0 * L;
		S.Rise = 0.8;
		S.Spread = 0.8 * L;
		S.Opacity = 0.35 * Amount;
		S.Colour[0] = 0.42; S.Colour[1] = 0.36; S.Colour[2] = 0.27;
		return S;
	}

	/** La scia di condensazione: lunga (una vita di 40 s), bianca, che si allarga e non sale. */
	inline FPuffSettings ContrailSettings(double Scale)
	{
		FPuffSettings S;
		const double L = std::clamp(Scale / 15.0, 0.3, 4.0);
		S.Rate = 6.0;
		S.Life = 40.0;
		S.StartSize = 2.0 * L;
		S.EndSize = 40.0 * L;
		S.Rise = 0.0;
		S.Spread = 0.2;
		S.Opacity = 0.55;
		S.Colour[0] = S.Colour[1] = S.Colour[2] = 0.9;
		return S;
	}

	/** La scia bianca dietro una nave che va (Speed m/s): schiuma bassa che si allarga. */
	inline FPuffSettings WakeSettings(double Speed, double Scale)
	{
		FPuffSettings S;
		const double Amount = std::clamp((std::fabs(Speed) - 1.5) / 8.0, 0.0, 1.0);
		const double L = std::clamp(Scale / 30.0, 0.3, 6.0);
		S.Rate = 3.0 * Amount;
		S.Life = 20.0;
		S.StartSize = 2.0 * L;
		S.EndSize = 14.0 * L;
		S.Rise = 0.0;
		S.Spread = 0.4;
		S.WindFollow = 0.1;
		S.Opacity = 0.4 * Amount;
		S.Colour[0] = 0.85; S.Colour[1] = 0.9; S.Colour[2] = 0.92;
		return S;
	}

	/**
	 * Al piu' Capacity sbuffi vivi: se ritmo x vita e' di piu', il ritmo cala
	 * e gli sbuffi crescono (meno sbuffi, piu' grandi: la colonna resta
	 * quella). In Unreal ogni sbuffo e' un componente: meglio pochi.
	 */
	inline FPuffSettings FitPuffsToCapacity(FPuffSettings S, size_t Capacity)
	{
		const double Needed = S.Rate * S.Life, Room = static_cast<double>(std::max<size_t>(1, Capacity));
		if (Needed <= Room) { return S; }
		const double Grow = std::sqrt(Needed / Room);
		S.Rate = Room / S.Life;
		S.StartSize *= Grow;
		S.EndSize *= Grow;
		return S;
	}

	struct FPuff
	{
		double Position[3] = { 0, 0, 0 };
		double Velocity[3] = { 0, 0, 0 };
		double Age = 0.0;
		bool bAlive = false;
	};

	struct FPuffEmitter
	{
		std::vector<FPuff> Puffs;
		double Accumulator = 0.0;
		uint32_t Seed = 12345;

		explicit FPuffEmitter(size_t Capacity = 24, uint32_t InSeed = 12345) : Puffs(Capacity), Seed(InSeed ? InSeed : 1) {}

		/** Un numero a caso in [-1, 1] (xorshift: lo stesso seme, gli stessi sbuffi: i test). */
		double Random()
		{
			Seed ^= Seed << 13;
			Seed ^= Seed >> 17;
			Seed ^= Seed << 5;
			return static_cast<double>(Seed) / 2147483647.5 - 1.0;
		}

		size_t AliveCount() const
		{
			size_t N = 0;
			for (const FPuff& P : Puffs) { N += P.bAlive ? 1 : 0; }
			return N;
		}
	};

	/** Il diametro di uno sbuffo adesso (m). */
	inline double PuffSize(const FPuff& Puff, const FPuffSettings& S)
	{
		const double T = std::clamp(Puff.Age / std::max(S.Life, 1e-3), 0.0, 1.0);
		return S.StartSize + (S.EndSize - S.StartSize) * std::sqrt(T);
	}

	/** L'opacita' di uno sbuffo adesso: compare in fretta (il primo decimo della vita), poi svanisce piano. */
	inline double PuffOpacity(const FPuff& Puff, const FPuffSettings& S)
	{
		const double T = std::clamp(Puff.Age / std::max(S.Life, 1e-3), 0.0, 1.0);
		const double In = std::min(1.0, T / 0.1);
		const double Out = 1.0 - T;
		return S.Opacity * In * Out * Out;
	}

	/**
	 * Un passo: gli sbuffi invecchiano, si muovono (salita che rallenta,
	 * sempre piu' vento) e muoiono; se bEmit, ne nascono di nuovi alla
	 * sorgente (con il ritmo, nel primo posto libero; se non c'e', al posto
	 * del piu' vecchio). Source, Up (versore) e Wind (m/s) nell'ECEF.
	 */
	inline void StepPuffs(FPuffEmitter& E, const FPuffSettings& S, const double Source[3], const double Up[3], const double Wind[3], double Dt, bool bEmit)
	{
		const double Step = std::clamp(Dt, 0.0, 0.5);
		for (FPuff& P : E.Puffs)
		{
			if (!P.bAlive) { continue; }
			P.Age += Step;
			if (P.Age >= S.Life) { P.bAlive = false; continue; }
			const double Follow = S.WindFollow * std::min(1.0, P.Age / std::max(S.Life * 0.5, 1e-3));
			// La spinta del calore si spegne con il tempo: la velocita' propria cala (attrito dell'aria).
			const double Drag = std::exp(-Step / std::max(S.Life * 0.4, 1e-3));
			for (int I = 0; I < 3; ++I)
			{
				P.Velocity[I] *= Drag;
				P.Position[I] += (P.Velocity[I] + Wind[I] * Follow) * Step;
			}
		}
		if (!bEmit) { E.Accumulator = 0.0; return; }
		E.Accumulator += S.Rate * Step;
		while (E.Accumulator >= 1.0 && !E.Puffs.empty())
		{
			E.Accumulator -= 1.0;
			FPuff* Slot = nullptr;
			for (FPuff& P : E.Puffs) { if (!P.bAlive) { Slot = &P; break; } }
			if (!Slot)
			{
				Slot = &E.Puffs[0];
				for (FPuff& P : E.Puffs) { if (P.Age > Slot->Age) { Slot = &P; } }
			}
			Slot->bAlive = true;
			Slot->Age = 0.0;
			for (int I = 0; I < 3; ++I)
			{
				Slot->Position[I] = Source[I];
				Slot->Velocity[I] = Up[I] * S.Rise + E.Random() * S.Spread;
			}
		}
	}

	// =========================================================================
	//  I detriti
	// =========================================================================

	struct FDebris
	{
		double Position[3] = { 0, 0, 0 };
		double Velocity[3] = { 0, 0, 0 };
		/** L'orientamento: le colonne sono gli assi del pezzo (avanti, destra, alto) nell'ECEF. */
		double Axes[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
		/** La velocita' angolare (rad/s, nell'ECEF). */
		double Spin[3] = { 0, 0, 0 };
		double Age = 0.0;
		bool bResting = false;
	};

	namespace EffectsDetail
	{
		/** Ruota il vettore V attorno all'asse (versore) di Angle radianti (Rodrigues). */
		inline void Rotate(double V[3], const double Axis[3], double Angle)
		{
			const double C = std::cos(Angle), S = std::sin(Angle);
			const double Dot = V[0] * Axis[0] + V[1] * Axis[1] + V[2] * Axis[2];
			const double Cross[3] = { Axis[1] * V[2] - Axis[2] * V[1], Axis[2] * V[0] - Axis[0] * V[2], Axis[0] * V[1] - Axis[1] * V[0] };
			for (int I = 0; I < 3; ++I) { V[I] = V[I] * C + Cross[I] * S + Axis[I] * Dot * (1.0 - C); }
		}
	}

	/**
	 * Un passo di un detrito: gravita' (lungo -Up), rotazione; se sta sotto il
	 * terreno (HeightAbove < 0, la quota del suo punto piu' basso sopra il
	 * suolo) e scende, rimbalza: la velocita' verticale si inverte e cala
	 * (Restitution), quella orizzontale cala per l'attrito; troppo lento, si
	 * ferma. Un detrito fermo non si muove piu'.
	 */
	inline void StepDebris(FDebris& D, const double Up[3], double HeightAbove, double Dt, double Restitution = 0.3, double Friction = 0.5)
	{
		if (D.bResting) { return; }
		const double Step = std::clamp(Dt, 0.0, 0.1);
		D.Age += Step;
		for (int I = 0; I < 3; ++I) { D.Velocity[I] -= Up[I] * 9.80665 * Step; }
		const double Vertical = D.Velocity[0] * Up[0] + D.Velocity[1] * Up[1] + D.Velocity[2] * Up[2];
		if (HeightAbove <= 0.0 && Vertical < 0.0)
		{
			// Il rimbalzo: la componente verticale si gira e cala, quella orizzontale cala per l'attrito.
			double Horizontal[3];
			for (int I = 0; I < 3; ++I) { Horizontal[I] = D.Velocity[I] - Up[I] * Vertical; }
			for (int I = 0; I < 3; ++I) { D.Velocity[I] = Horizontal[I] * (1.0 - Friction) - Up[I] * Vertical * Restitution; }
			for (double& W : D.Spin) { W *= 0.5; }
			// Riportato sul terreno.
			for (int I = 0; I < 3; ++I) { D.Position[I] -= Up[I] * HeightAbove; }
			const double Speed = std::sqrt(D.Velocity[0] * D.Velocity[0] + D.Velocity[1] * D.Velocity[1] + D.Velocity[2] * D.Velocity[2]);
			if (Speed < 0.8) { D.bResting = true; for (double& V : D.Velocity) { V = 0.0; } return; }
		}
		for (int I = 0; I < 3; ++I) { D.Position[I] += D.Velocity[I] * Step; }
		const double Rate = std::sqrt(D.Spin[0] * D.Spin[0] + D.Spin[1] * D.Spin[1] + D.Spin[2] * D.Spin[2]);
		if (Rate > 1e-9)
		{
			const double Axis[3] = { D.Spin[0] / Rate, D.Spin[1] / Rate, D.Spin[2] / Rate };
			for (int A = 0; A < 3; ++A)
			{
				double Column[3] = { D.Axes[0][A], D.Axes[1][A], D.Axes[2][A] };
				EffectsDetail::Rotate(Column, Axis, Rate * Step);
				for (int I = 0; I < 3; ++I) { D.Axes[I][A] = Column[I]; }
			}
		}
	}
}
