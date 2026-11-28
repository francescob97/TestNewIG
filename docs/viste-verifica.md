# Viste multiple — come provarle

> Le decisioni sono in `docs/viste-design.md`; il racconto per chi impara in
> `docs/manuale/25-viste.md`.

## 0. Cosa è già provato qui, senza Unreal

**C++** (`geoviews_tests`, 50 controlli):

1. **la proiezione**: simmetrica uguale a quella di Unreal (M00 = 1/tan(metà
   campo), M11 dalle proporzioni); i bordi a ±1, la Z invertita (1 al piano
   vicino, verso 0 lontano); fuori asse (−10..+50, −5..+25) i bordi a ±1, il
   centro dello schermo a metà delle tangenti, l'asse della vista in basso a
   sinistra;
2. **i canali**: tre da 60 gradi girati a −60, 0, +60, i bordi che combaciano,
   da −90 a +90; cinque da 45; lo specchietto (dietro, girato, le proporzioni
   dei pixel);
3. **gli assi girati**: imbardata, beccheggio e rollio di 90 gradi uno per uno;
   300 rotazioni a caso uguali a quelle della matrice di `FRotator`; la base
   resta ortonormale e della stessa mano;
4. **la vista per la selezione**: la stessa posizione, il canale sinistro a
   −60 gradi, il campo verticale e i pixel del canale, le proporzioni dei gradi
   (non dei pixel), la soglia dell'occhio; fuori asse si guarda al centro;
5. **la selezione con più viste**: due viste uguali come una; avanti e dietro
   con il frustum acceso: l'unione vede anche dietro, davanti non cambia, e su
   441 punti non è mai più grossolana della vista migliore; di lato, fuori da
   tutte e due, niente; una vista a 80 km affina il terreno sotto di sé (dal
   livello 10 al 15) senza cambiare quello sotto la principale; a 2 m da terra
   80 km sono oltre l'orizzonte, la seconda vista li vede; il canale laterale
   con il fattore "fuori vista" 4: di lato fine come se la camera guardasse là;
   l'isteresi resta giusta con più viste.

Le mutazioni provate (i segni e gli spostamenti della matrice, il piano
vicino, i canali girati, lo specchio, i segni del rollio e del beccheggio, il
centro del frustum, i pixel, le proporzioni, la vista più esigente invece
della meno, il frustum, l'orizzonte, la distanza e il margine "fuori vista"
della vista sbagliata, l'isteresi) fanno fallire almeno un controllo.

## 1. In Unreal: i canali

1. Compila (moduli nuovi: nessuno; GeoRender ora dipende da Slate e SlateCore).
2. Play, il terreno aperto, poi `geo.Views.Channels 3 180 40 960 540`.
   Si aprono tre finestre, *Canale1*, *Canale2*, *Canale3*.
3. **I bordi combaciano**: metti le finestre una accanto all'altra (sinistra,
   centro, destra). Una strada o la linea dell'orizzonte deve passare da una
   finestra all'altra senza scalini (solo la piega dei 60 gradi). Gira la
   camera in fretta: i bordi non devono staccarsi (se si staccano, i canali
   sono un frame indietro: sezione 9 del design).
4. **Il terreno**: `geo.Lod.Debug 1` dice "per 4 viste". Nei canali laterali
   il terreno vicino deve essere fine come davanti. Poi `geo.Views.Lod 0`: ai
   lati (fuori dal campo della finestra principale) le tile diventano
   grossolane; `geo.Views.Lod 1` le riaffina.
5. **La luce ai bordi**: verso il sole un canale può essere più scuro degli
   altri (l'esposizione automatica di ognuno). `geo.Views.Exposure 13`: tutti
   uguali. `geo.Views.Exposure auto` per tornare.
6. `geo.Views.Window Canale1 0 0 1920 1080 1` mette il canale senza bordi in
   alto a sinistra (su un sistema con più monitor: le coordinate del monitor).

## 2. Lo specchietto, una vista fuori asse, un punto fisso

1. `geo.Views.Mirror`: una finestra larga e bassa, guarda dietro; muovendoti
   in avanti le cose si allontanano, e ciò che è a destra dietro di te sta a
   destra nello specchietto (come in macchina).
2. `geo.Views.OffAxis Cupola 0 0 0 -10 50 -5 25`: guarda dritto ma vede 50
   gradi a destra e solo 10 a sinistra; l'orizzonte deve essere basso nella
   finestra (vede 25 gradi in su e 5 in giù).
3. `geo.Views.Pose Cupola 45.07 7.69 600 270 -10`: la vista smette di seguire
   la camera e guarda verso ovest da 600 m sopra Torino (con il dataset di
   Torino). Volando via, la vista resta là e il terreno sotto di lei resta
   fine (`geo.Lod.Debug 1`). `geo.Views.Eye Cupola` per tornare.
4. `geo.Views.List`, poi `geo.Views.Remove tutte`.

## 3. Con CIGI

1. `geo.Cigi.Listen`, poi `geoworld demo-cigi --to 127.0.0.1` (capitolo 22).
2. `geo.Cigi.ViewWindows 1`. L'host finto manda la vista 0 (la camera); se
   l'host manda altre viste (View Control con un altro numero di vista), si
   apre una finestra `CIGI<n>` per ognuna, attaccata alla sua entità.
   `geo.Cigi.Views` le segna "[finestra CIGIn]".
3. Chiudi una finestra a mano: non si riapre (la vista c'è ancora, ferma:
   `geo.Views.List` dice "FERMA"). `geo.Views.Window CIGI1` la riapre.
4. `geo.Cigi.ViewWindows 0`: le finestre di CIGI si chiudono.

## 4. Rischi di compilazione

| Dove | Rischio |
|---|---|
| `FSlateRenderTransform(FScale2D(...))` | `FScale2D` a doppia precisione in qualche versione: allora `FScale2f` |
| `bUseCustomProjectionMatrix`, `CustomProjectionMatrix` | proprietà di `USceneCaptureComponent2D`; se il nome cambiasse, la cattura userebbe il suo campo simmetrico (`FOVAngle`, già impostato) |
| `SWindow` (`FocusWhenFirstShown`, `CreateTitleBar`...) | argomenti di Slate che cambiano poco, ma cambiano |
| `InitCustomFormat(..., PF_FloatRGBA, true)` | se i colori fossero sbiaditi o scuri, il formato della texture e `CaptureSource` vanno insieme (sezione 2 del design) |
