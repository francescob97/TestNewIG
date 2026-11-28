# Viste multiple — più camere: decisioni e motivazioni

> Il racconto per chi impara è in `docs/manuale/25-viste.md`; come provarlo in
> `docs/viste-verifica.md`.

## 1. Che cosa serve

Un generatore di immagini raramente ha una vista sola:

- i **canali** di un simulatore: tre o cinque proiettori (o monitor) affiancati
  che insieme fanno 180 o 225 gradi; ognuno guarda da un lato e i bordi devono
  **combaciare**;
- i canali di un **cupolino**: guardano tutti dritto ma vedono di più da una
  parte (un frustum **fuori asse**); CIGI li descrive così (View Definition:
  sinistra, destra, alto, basso);
- lo **specchietto**: guarda dietro, e l'immagine è girata;
- le **viste dell'host** CIGI diverse da quella del pilota: la vista
  dell'istruttore, un'altra entità, un sensore;
- una vista da un **punto fisso** (una torre di controllo, una telecamera).

E il terreno deve essere giusto in **tutte**: la scelta delle tile (Fase 4,
capitolo 11) guardava solo la camera principale.

## 2. Le scelte

| Domanda | Scelta | Perché |
|---|---|---|
| Come si disegna una vista in più | una `USceneCaptureComponent2D` per vista, in una texture | è il modo di Unreal per più punti di vista nello stesso processo; nDisplay serve per più macchine (sezione 8) |
| Dove si vede | una **finestra di Slate** sua (`SWindow` + `SImage`), spostabile su un monitor, senza bordi per un proiettore; o nessuna finestra (la texture la prende un widget o un materiale: `GetViewTexture`) | una finestra per canale è quello che si mette su un monitor o su un proiettore |
| Il frustum | sempre una **matrice di proiezione nostra** (`bUseCustomProjectionMatrix`), anche se simmetrico | i gradi del canale si rispettano esattamente anche quando non tornano con i pixel (60 × 40 gradi su 1920 × 1080), e la proiezione è la stessa della selezione delle tile |
| Lo specchio | si gira l'**immagine** (la trasformazione di `SImage`), non la proiezione | una proiezione con x girata invertirebbe anche il verso dei triangoli, e il motore scarterebbe le facce sbagliate |
| La posa dei canali | ogni frame dalla **vista attiva** (la stessa che usa il LOD), girata come il canale | i canali hanno la posa della vista principale di quel frame: i bordi combaciano anche girando in fretta |
| Il terreno | **una selezione** che vede tutte le viste (`SelectTilesMulti`) | una tile è scartata solo se nessuna vista la vede, e prende il dettaglio della vista più esigente: niente tile grossolane nei canali laterali, niente vuoto sotto una vista lontana |
| L'esposizione | automatica per vista, oppure un **EV100 fisso per tutte** (`geo.Views.Exposure`) | le auto-esposizioni di canali diversi vedono cose diverse (uno il cielo, l'altro il suolo) e ai bordi la luce salta |
| I colori | texture lineare a 16 bit, cattura "con la curva dei toni, in lineare" | lineare dentro e lineare fuori: chi mostra (Slate) corregge la gamma una volta sola; con 8 bit e il colore finale LDR la gamma si applica due volte o nessuna, secondo il formato |

## 3. Lo strato puro: `Views/ViewChannels.h`

Provato senza Unreal (`geoviews_tests`):

- **`FFrustumAngles`**: sinistra, destra, alto, basso in gradi (sinistra e
  basso negativi, come CIGI); `SymmetricFrustum(campo, proporzioni)`.
- **`OffAxisProjection(frustum, near)`**: la matrice di Unreal per un frustum
  qualsiasi. Unreal usa la **Z invertita** (1 al piano vicino, 0 all'infinito)
  e il piano lontano all'infinito, come `FReversedZPerspectiveMatrix`; lo spazio
  della vista ha x a destra, y in su, z avanti; le matrici sono per vettori
  riga. Con `l, r, b, t` le tangenti degli angoli:

  ```
  | 2/(r-l)          0                0     0 |
  | 0                2/(t-b)          0     0 |
  | -(r+l)/(r-l)    -(t+b)/(t-b)      0     1 |
  | 0                0                near  0 |
  ```

  Diviso per z, il bordo sinistro (x/z = l) va a −1, il destro a +1; il
  centro dello schermo sta a metà delle **tangenti**, non degli angoli.
- **`FChannel`**: la rotazione rispetto all'occhio (imbardata a destra,
  beccheggio in su, rollio a destra: come CIGI e come `FRotator`), il frustum,
  i pixel, lo specchio. `SideBySide(n, campo totale, campo verticale)`: canali
  girati al centro della loro fetta, con i bordi che combaciano.
  `RearMirror(...)`.
- **`RotateBasis`**: gli assi dell'occhio girati nell'ordine di Unreal
  (imbardata, poi beccheggio attorno alla destra nuova, poi rollio attorno
  all'avanti nuovo). I test lo confrontano con la matrice di `FRotator`
  scritta per conto suo, su 300 rotazioni a caso.
- **`ChannelSelectionView(occhio, canale)`**: la vista di un canale per la
  scelta delle tile. Il selettore vuole un frustum simmetrico: l'asse si gira
  al **centro** del frustum del canale e gli angoli sono le sue ampiezze
  (fuori asse il frustum simmetrico che lo contiene è un po' più largo, ma il
  margine della selezione c'è comunque). `SelectionViewAt`: lo stesso da un
  punto e da assi qualsiasi (una vista attaccata a un'entità, un punto fisso).

## 4. La selezione che vede tutte le viste

`Quadtree::SelectTilesMulti(viste, n, ...)`; `SelectTiles` è il caso di una
vista sola, identico a prima. Per ogni nodo, ogni vista dice la sua:

1. se la vista scarta per frustum (solo in modo classico) o il nodo è oltre il
   **suo** orizzonte, la vista non conta;
2. se nessuna vista conta: scartato (per frustum se tutte scartavano per
   frustum, se no per orizzonte);
3. altrimenti ogni vista calcola l'errore su schermo con la **sua** distanza,
   il **suo** campo verticale, i **suoi** pixel, la **sua** soglia (con il
   fattore "fuori vista" e l'isteresi), e vince la più esigente: quella con il
   rapporto errore/soglia più alto.

Così l'unione non è mai più grossolana della vista migliore (provato su 441
punti), e la soglia "fuori vista" (`OutOfViewErrorFactor`, capitolo 11) non
punisce più un canale laterale: per il canale quella zona è **dentro**.

`UGeoQuadtreeSubsystem::SetExtraViewsProvider`: chi possiede le viste registra
una funzione che, a ogni selezione, riceve la vista principale e aggiunge le
sue. Le viste in più prendono dalla principale la soglia, i margini, il modo
(vista-indipendente o classico) e l'isteresi. Il **piano di residenza**
(precarico, capitolo 11) resta della vista principale: le viste in più
chiedono le loro tile come richieste di disegno.

## 5. Il subsystem: `UGeoViewsSubsystem`

Solo nel gioco e nel Play. Ogni vista (al massimo 16) ha una cattura, una
texture, e forse una finestra. Tre modi di stare al mondo:

| Modo | La posa | Chi |
|---|---|---|
| **Occhio** | la vista attiva, girata come il canale | i canali, lo specchietto, `geo.Views.Add` |
| **Mondo** | la dice qualcuno a ogni frame (`SetViewWorldPose`, `SetViewPose` in Blueprint) | CIGI, un Blueprint |
| **Geo** | un punto fisso (latitudine, longitudine, quota) con rotta, beccheggio e rollio rispetto al nord e all'orizzonte del posto; convertito a ogni frame, quindi giusto anche dopo un rebase | `geo.Views.Pose` |

In tutti i modi il canale si gira rispetto alla posa di base (a zero per le
viste di CIGI, che hanno già i loro angoli).

**Chiudere la finestra** non toglie la vista: la cattura si ferma (non costa
più niente, non chiede tile) e `geo.Views.Window` la riapre. Così una vista di
CIGI chiusa dall'utente non si riapre da sola al frame dopo.

## 6. CIGI

`geo.Cigi.ViewWindows 1` (o l'impostazione *CIGI → Cigi View Windows*): ogni
vista dell'host **tranne quella della camera** si apre in una finestra sua,
`CIGI<n>`, in modo Mondo: la posa con la stessa formula della camera
(`UGeoEntitySubsystem::GetEntityViewPose`, la stessa di `AttachCamera`: lo
spostamento negli assi del corpo, gli angoli rispetto al corpo), il campo di
View Definition (fuori asse se l'host lo manda così; 60 × 40 se non l'ha
mandato), lo specchio di *Mirror Mode* (orizzontale, verticale, tutti e due).
Le viste che l'host non manda più si tolgono.

## 7. Il costo

Ogni vista **ridisegna la scena intera**: ombre, Lumen, nuvole, post-processo.
Tre canali costano circa tre volte la vista principale (che resta: è la
finestra dell'operatore). Le leve: meno pixel per canale, `geo.Views.Lod 0`
per una vista che non deve affinare il terreno, chiudere le finestre che non
servono.

Il terreno: con tre canali da 60 gradi il terreno ha qualche tile in più (nei
test 243 → 322 con il canale laterale); in modo vista-indipendente la memoria
c'era già quasi tutta.

## 8. Più macchine: nDisplay, e le istanze sincronizzate

Una macchina sola con più catture va bene per due o tre canali piccoli, lo
specchietto, una vista dell'istruttore. Un simulatore vero ha **una macchina
per canale**: è il lavoro delle istanze sincronizzate (il prossimo pezzo).
Unreal ha **nDisplay** per questo (un cluster di nodi con la stessa scena, un
viewport per nodo, frustum fuori asse, sincronizzazione dei frame); lo strato
puro di qui serve anche lì: la stessa `OffAxisProjection` e la stessa
`ChannelSelectionView`, una per nodo.

## 9. Rischi (scritto senza compilare in Unreal)

- **La matrice di proiezione personalizzata** della cattura: Unreal la usa
  com'è (Z invertita, vettori riga). Se i canali venissero capovolti o
  schiacciati, la convenzione della matrice è il primo indiziato (i test la
  provano contro quella di `FReversedZPerspectiveMatrix` per il caso
  simmetrico).
- **`FSlateRenderTransform(FScale2D(-1, 1))`**: in alcune versioni `FScale2D`
  è a doppia precisione e la trasformazione di Slate a singola; se non compila,
  `FScale2f`.
- **Le catture e Lumen**: alcune funzioni del renderer (Lumen, le riflessioni
  in spazio schermo) nelle catture sono diverse o spente; un canale potrebbe
  essere un po' diverso dalla vista principale. Fra canali (tutti catture) no.
- **L'ordine dei tick**: i canali leggono la vista attiva nel loro tick; il
  PlayerCameraManager la calcola prima dei tick degli oggetti come questo. Se
  i canali fossero un frame indietro, girando in fretta i bordi non
  combacerebbero: si vedrebbe subito.

## 10. Che cosa manca

- la vista principale come uno dei canali (oggi è la finestra dell'operatore,
  con il suo campo): per farlo serve una proiezione fuori asse anche per lei;
- la correzione della **distorsione** per gli schermi curvi e la fusione dei
  bordi fra proiettori (*warp and blend*: nDisplay la fa);
- vegetazione, edifici, lampioni e meteo scelgono ancora attorno alla camera
  principale: una vista lontana vede il terreno giusto ma non gli alberi;
- le istanze sincronizzate (più macchine): il prossimo pezzo.
