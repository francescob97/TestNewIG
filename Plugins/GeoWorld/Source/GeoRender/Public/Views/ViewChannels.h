// =============================================================================
//  ViewChannels.h -- Piu' viste: i canali di un simulatore. STRATO: C++ PURO.
//
//  Un generatore di immagini raramente ha una vista sola. Un simulatore di
//  volo ha tre o cinque CANALI affiancati (sinistra, centro, destra: ognuno un
//  proiettore o un monitor), uno specchietto, un monitor del sensore; un
//  istruttore guarda da fuori. Ogni vista e':
//
//   - un PUNTO di vista: l'occhio (la camera principale, o un'entita') piu'
//     una rotazione relativa (imbardata a destra, beccheggio in su, rollio a
//     destra, come CIGI);
//   - un FRUSTUM, spesso NON simmetrico: i canali di un cupolino guardano
//     diritto ma vedono di piu' da una parte (gli angoli sinistro, destro,
//     alto, basso di CIGI View Definition). Unreal vuole allora una matrice di
//     proiezione sua (OffAxisProjection);
//   - una risoluzione.
//
//  E il terreno: la scelta delle tile (Quadtree/TileSelector.h) deve vedere
//  TUTTE le viste, se no i canali laterali avrebbero tile grossolane (sono
//  "fuori vista" per la camera principale) e una vista lontana nessuna.
//  ChannelSelectionView fa la vista per la selezione di un canale.
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "Geo/GeoTypes.h"
#include "Quadtree/QuadtreeTypes.h"

namespace GeoWorld::Views
{
	using Core::FEcef;

	/** Gli angoli del frustum, gradi, rispetto all'asse della vista: sinistra e basso negativi (come CIGI). */
	struct FFrustumAngles
	{
		double Left = -30.0, Right = 30.0, Top = 20.0, Bottom = -20.0;

		double HorizontalFov() const { return Right - Left; }
		double VerticalFov() const { return Top - Bottom; }
		bool IsSymmetric() const { return std::fabs(Left + Right) < 1e-9 && std::fabs(Top + Bottom) < 1e-9; }
	};

	/** Un frustum simmetrico dal campo orizzontale e dalle proporzioni (larghezza / altezza). */
	inline FFrustumAngles SymmetricFrustum(double HorizontalFovDeg, double Aspect)
	{
		const double HalfH = 0.5 * HorizontalFovDeg * Core::DegToRad;
		const double HalfV = std::atan(std::tan(HalfH) / std::max(Aspect, 1e-6));
		FFrustumAngles F;
		F.Right = HorizontalFovDeg * 0.5;
		F.Left = -F.Right;
		F.Top = HalfV * Core::RadToDeg;
		F.Bottom = -F.Top;
		return F;
	}

	/** Una matrice 4x4 a righe, per vettori riga (la convenzione di FMatrix di Unreal). */
	struct FMatrix4
	{
		double M[4][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
	};

	/**
	 * La proiezione di Unreal per un frustum qualsiasi: Z invertita (vicino 1,
	 * infinito 0) e piano lontano all'infinito, come FReversedZPerspectiveMatrix,
	 * ma con il centro spostato. Lo spazio della vista di Unreal ha x a destra,
	 * y in su, z in avanti; il clip e' (x M00 + z M20, y M11 + z M21, Near, z):
	 * diviso per z, il bordo sinistro (x/z = tan Left) va a -1, il destro a +1.
	 * Near in unita' Unreal.
	 */
	inline FMatrix4 OffAxisProjection(const FFrustumAngles& F, double Near)
	{
		const double L = std::tan(F.Left * Core::DegToRad), R = std::tan(F.Right * Core::DegToRad);
		const double B = std::tan(F.Bottom * Core::DegToRad), T = std::tan(F.Top * Core::DegToRad);
		FMatrix4 P;
		P.M[0][0] = 2.0 / (R - L);
		P.M[1][1] = 2.0 / (T - B);
		P.M[2][0] = -(R + L) / (R - L);
		P.M[2][1] = -(T + B) / (T - B);
		P.M[2][3] = 1.0;
		P.M[3][2] = Near;
		return P;
	}

	/** Un punto della vista (x destra, y su, z avanti) proiettato: le coordinate NDC e la profondita'. */
	inline void Project(const FMatrix4& P, double X, double Y, double Z, double& OutX, double& OutY, double& OutDepth)
	{
		const double W = X * P.M[0][3] + Y * P.M[1][3] + Z * P.M[2][3] + P.M[3][3];
		OutX = (X * P.M[0][0] + Y * P.M[1][0] + Z * P.M[2][0] + P.M[3][0]) / W;
		OutY = (X * P.M[0][1] + Y * P.M[1][1] + Z * P.M[2][1] + P.M[3][1]) / W;
		OutDepth = (X * P.M[0][2] + Y * P.M[1][2] + Z * P.M[2][2] + P.M[3][2]) / W;
	}

	/** Un canale: il suo nome, la rotazione rispetto all'occhio, il frustum, i pixel, se e' uno specchio. */
	struct FChannel
	{
		std::string Name;
		/** Gradi: imbardata a destra, beccheggio in su, rollio a destra (come CIGI e come Unreal). */
		double Yaw = 0.0, Pitch = 0.0, Roll = 0.0;
		FFrustumAngles Frustum;
		int Width = 1280, Height = 720;
		/** Uno specchietto: l'immagine si gira da sinistra a destra (lo fa chi la mostra, non la proiezione). */
		bool bMirror = false;
	};

	/**
	 * Count canali affiancati che coprono TotalHorizontalDeg (tre da 60 = 180
	 * gradi): ognuno simmetrico, girato al centro della sua fetta, bordi che
	 * combaciano.
	 */
	inline std::vector<FChannel> SideBySide(int Count, double TotalHorizontalDeg, double VerticalDeg, int Width, int Height)
	{
		std::vector<FChannel> Out;
		const int N = std::max(1, Count);
		const double Each = TotalHorizontalDeg / N;
		for (int I = 0; I < N; ++I)
		{
			FChannel C;
			C.Name = "canale " + std::to_string(I + 1);
			C.Yaw = -0.5 * TotalHorizontalDeg + Each * (I + 0.5);
			C.Frustum.Left = -0.5 * Each;
			C.Frustum.Right = 0.5 * Each;
			C.Frustum.Top = 0.5 * VerticalDeg;
			C.Frustum.Bottom = -0.5 * VerticalDeg;
			C.Width = Width;
			C.Height = Height;
			Out.push_back(C);
		}
		return Out;
	}

	/** Lo specchietto retrovisore: guarda dietro, e l'immagine e' girata. */
	inline FChannel RearMirror(double HorizontalFovDeg, int Width, int Height)
	{
		FChannel C;
		C.Name = "specchietto";
		C.Yaw = 180.0;
		C.Frustum = SymmetricFrustum(HorizontalFovDeg, static_cast<double>(Width) / std::max(1, Height));
		C.Width = Width;
		C.Height = Height;
		C.bMirror = true;
		return C;
	}

	/** Gli assi dell'occhio girati di imbardata, beccheggio e rollio (gradi), nell'ordine di CIGI e di Unreal. */
	inline void RotateBasis(const FEcef& Forward, const FEcef& Right, const FEcef& Up, double YawDeg, double PitchDeg, double RollDeg,
		FEcef& OutForward, FEcef& OutRight, FEcef& OutUp)
	{
		const double Y = YawDeg * Core::DegToRad, P = PitchDeg * Core::DegToRad, R = RollDeg * Core::DegToRad;
		// Imbardata (a destra) attorno all'alto.
		const FEcef F1 = Forward * std::cos(Y) + Right * std::sin(Y);
		const FEcef R1 = Right * std::cos(Y) - Forward * std::sin(Y);
		// Beccheggio (in su) attorno alla destra.
		const FEcef F2 = F1 * std::cos(P) + Up * std::sin(P);
		const FEcef U2 = Up * std::cos(P) - F1 * std::sin(P);
		// Rollio (a destra: l'ala destra scende) attorno all'avanti.
		OutForward = F2;
		OutRight = R1 * std::cos(R) - U2 * std::sin(R);
		OutUp = U2 * std::cos(R) + R1 * std::sin(R);
	}

	/**
	 * La vista di un canale per la scelta delle tile: l'occhio (Eye: posizione,
	 * assi, soglia, margini) girato come il canale. Il frustum della selezione
	 * e' simmetrico: l'asse si gira al centro del frustum del canale, e gli
	 * angoli sono le sue ampiezze (per la selezione basta: c'e' il margine).
	 */
	inline Quadtree::FViewParameters ChannelSelectionView(const Quadtree::FViewParameters& Eye, const FChannel& C)
	{
		Quadtree::FViewParameters V = Eye;
		const double CentreYaw = 0.5 * (C.Frustum.Left + C.Frustum.Right);
		const double CentrePitch = 0.5 * (C.Frustum.Top + C.Frustum.Bottom);
		RotateBasis(Eye.Forward, Eye.Right, Eye.Up, C.Yaw + CentreYaw, C.Pitch + CentrePitch, C.Roll, V.Forward, V.Right, V.Up);
		const double HalfH = 0.5 * C.Frustum.HorizontalFov() * Core::DegToRad;
		const double HalfV = 0.5 * C.Frustum.VerticalFov() * Core::DegToRad;
		V.VerticalFovRad = 2.0 * HalfV;
		V.AspectRatio = std::tan(HalfH) / std::max(std::tan(HalfV), 1e-6);
		V.ScreenHeightPixels = std::max(1, C.Height);
		return V;
	}

	/** Una vista per la selezione da un punto e degli assi qualsiasi (una vista attaccata a un'entita'). */
	inline Quadtree::FViewParameters SelectionViewAt(const Quadtree::FViewParameters& Template, const FEcef& Position, const FEcef& Forward,
		const FEcef& Right, const FEcef& Up, const FFrustumAngles& Frustum, int HeightPixels)
	{
		Quadtree::FViewParameters Base = Template;
		Base.CameraEcef = Position;
		Base.Forward = Forward;
		Base.Right = Right;
		Base.Up = Up;
		FChannel C;
		C.Frustum = Frustum;
		C.Height = HeightPixels;
		return ChannelSelectionView(Base, C);
	}
}
