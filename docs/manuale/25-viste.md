# Capitolo 25 — Più viste: i canali di un simulatore

> Una camera sola non basta: i canali affiancati, il cupolino che vede di più
> da una parte, lo specchietto, le viste dell'host CIGI. La proiezione fuori
> asse, la Z invertita di Unreal, i bordi che combaciano, lo specchio che si
> fa girando l'immagine, e il terreno che deve essere giusto in tutte le viste.
> Il capitolo di progetto è `docs/viste-design.md`; come provarlo è in
> `docs/viste-verifica.md`.

---

## L'idea in breve

Davanti a un pilota in un simulatore non c'è uno schermo: ci sono tre o cinque
**proiettori** affiancati, che insieme fanno 180 gradi o più. Ognuno è un
**canale**: una vista con il suo punto di vista girato (−60, 0, +60 gradi) e il
suo campo. Ai bordi le immagini devono **combaciare**: una strada che passa da
un canale all'altro non può fare uno scalino.

In Unreal una vista in più è una **SceneCapture**: un'altra camera che disegna
la scena in una texture. La texture la si mostra in una finestra, una per
canale, da mettere sul suo monitor o sul suo proiettore.

---

## 25.1 Che cos'è un frustum, e perché fuori asse

Il **frustum** è la piramide tronca di ciò che una camera vede: quattro angoli
(sinistra, destra, alto, basso) e due piani (vicino, lontano). Di solito è
**simmetrico**: 30 gradi a sinistra e 30 a destra.

Ma pensa a un cupolino: il proiettore di destra sta in alto e guarda lo
schermo di sbieco. Il pilota guarda dritto, e quel canale gli mostra da 10
gradi a sinistra a 50 a destra: un frustum **fuori asse**. Non è lo stesso che
girare la camera di 20 gradi: girandola, l'orizzonte si inclinerebbe sui bordi
e le linee verticali non resterebbero verticali. CIGI descrive i canali
proprio così (View Definition: sinistra, destra, alto, basso).

---

## 25.2 La matrice di proiezione di Unreal

Per disegnare, la scheda video porta ogni punto dallo spazio della camera
(x a destra, y in su, z avanti) a un quadrato da −1 a +1, con una matrice.
Scriviamo `l, r, b, t` le **tangenti** dei quattro angoli. Un punto sta sul
bordo sinistro quando x/z = l, sul destro quando x/z = r. Vogliamo che il
primo vada a −1 e il secondo a +1:

```
x_schermo = (x · 2/(r−l)  −  z · (r+l)/(r−l)) / z
```

Il secondo termine è lo **spostamento del centro**: se il frustum è simmetrico
(l = −r) vale zero. E il centro dello schermo sta a metà delle **tangenti**,
non degli angoli: con −10 e +50 gradi il centro guarda a 27 gradi a destra, non
a 20.

Poi Unreal ha due abitudini sue:

- la **Z invertita**: la profondità vale 1 al piano vicino e scende verso 0
  lontano. I numeri `float` sono più fitti vicino allo zero: così la
  precisione va alle cose lontane, che ne hanno più bisogno (a 50 km un errore
  di profondità fa "litigare" il terreno con la strada);
- il piano lontano **all'infinito**: la profondità è `near / z`, e basta.

E le matrici sono per **vettori riga**: il punto sta a sinistra della matrice.
La matrice intera è nel capitolo di progetto; i test provano che per un
frustum simmetrico è esattamente quella di Unreal (`FReversedZPerspectiveMatrix`).

---

## 25.3 I canali che combaciano

Tre canali da 60 gradi: girati a −60, 0, +60, ognuno da −30 a +30. Il bordo
destro del primo (−60 + 30 = −30) è il sinistro del secondo (0 − 30 = −30).
`SideBySide` li fa così per qualsiasi numero.

Ma combaciare nello **spazio** non basta: devono combaciare anche nel
**tempo**. Se il canale sinistro usasse la posa della camera del frame prima e
quello centrale quella di adesso, girando la testa i bordi si staccherebbero.
Per questo i canali prendono la posa, a ogni frame, dalla stessa vista attiva
che usa la vista principale.

E la **luce**: ogni cattura ha la sua esposizione automatica. Quella che guarda
il sole si scurisce, quella che guarda il prato no, e al bordo la luce salta.
`geo.Views.Exposure 13` dà a tutte la stessa esposizione.

---

## 25.4 Girare gli assi

Un canale è girato rispetto all'occhio: imbardata (a destra), beccheggio (in
su), rollio (a destra). L'ordine conta: prima l'imbardata, poi il beccheggio
attorno alla destra **nuova**, poi il rollio attorno all'avanti **nuovo**. È
l'ordine di `FRotator` di Unreal e anche quello di CIGI. Lo strato puro gira
gli assi così (`RotateBasis`), e i test lo confrontano con la matrice di
`FRotator` su 300 rotazioni a caso.

---

## 25.5 Lo specchietto

Uno specchio guarda dietro e mostra l'immagine **girata**: ciò che è alla tua
destra dietro di te lo vedi a destra.

La tentazione è girare la proiezione (x → −x). Ma girare un asse cambia il
**verso** dei triangoli: quelli che la scheda video vedeva in senso orario ora
li vede in senso antiorario, e scarta le facce sbagliate. Si vedrebbe l'interno
delle case. Allora si fa l'opposto: si disegna normale, e si gira l'**immagine**
quando la si mostra (una scala di −1 sull'immagine della finestra).

---

## 25.6 Il terreno in tutte le viste

Il terreno (capitoli 5 e 11) sceglie le tile guardando la camera: fini vicino,
grossolane lontano, e con la selezione vista-indipendente un po' più
grossolane **fuori dalla vista** (il fattore 4 del capitolo 11). Con più viste
questo diventa sbagliato due volte:

1. i canali laterali guardano proprio dove la camera principale **non**
   guarda: avrebbero le tile grossolane del "fuori vista";
2. una vista lontana (una telecamera a 80 km, una vista CIGI su un'altra
   entità) avrebbe sotto di sé le tile che vanno bene per chi la guarda da 80
   km: quasi niente.

La soluzione è una selezione sola che vede **tutte** le viste. Per ogni tile
ogni vista dice la sua, con la sua distanza, il suo campo, i suoi pixel, il
suo orizzonte:

- se nessuna vista la vede, è scartata;
- se no, vince la **più esigente**: si affina se anche una sola vista lo
  chiede.

Il risultato non è mai più grossolano della vista migliore (i test lo provano
su 441 punti), e una vista lontana affina il terreno sotto di sé senza toccare
quello sotto la camera.

---

## 25.7 Tre modi di stare al mondo

| Modo | Dove sta la vista | Esempio |
|---|---|---|
| **Occhio** | segue la camera, girata | i canali, lo specchietto |
| **Mondo** | la posa la dice qualcun altro, a ogni frame | una vista di CIGI attaccata a un'entità |
| **Geo** | un punto fisso sulla Terra (latitudine, longitudine, quota, rotta) | una torre, una telecamera |

Il modo Geo ricalcola la posizione a ogni frame dai gradi: dopo un rebase
(capitolo 2) l'origine si sposta, e un punto fisso in coordinate Unreal non
sarebbe più lo stesso posto.

Con CIGI (`geo.Cigi.ViewWindows 1`) ogni vista dell'host, tranne quella della
camera, apre una finestra sua, attaccata alla sua entità con la stessa formula
della camera in cabina (capitolo 22).

---

## 25.8 Quanto costa

Ogni vista **ridisegna tutto**: ombre, illuminazione, nuvole, post-processo.
Tre canali più la finestra principale: circa quattro volte il lavoro. Su una
macchina sola va bene per due o tre canali piccoli, uno specchietto, una vista
dell'istruttore. Un simulatore vero ha **una macchina per canale**, tutte con
la stessa scena nello stesso istante: è il prossimo pezzo, le istanze
sincronizzate. (Unreal ha nDisplay per questo; la proiezione fuori asse e la
vista per le tile di questo capitolo servono anche lì.)

---

## 25.9 Provarlo

```
Unreal (Play):   geo.Views.Channels 3 180 40 960 540
                 geo.Views.Mirror
                 geo.Views.List
                 geo.Views.Exposure 13
                 geo.Views.Remove tutte
```

---

## Riassunto

- Un **canale** è una vista girata con il suo frustum; i canali affiancati
  devono combaciare nello spazio, nel tempo e nella luce.
- Un frustum **fuori asse** non è una camera girata: è una proiezione con il
  centro spostato (a metà delle tangenti).
- Unreal: **Z invertita**, piano lontano all'**infinito**, vettori riga.
- Gli assi si girano nell'ordine di `FRotator`: imbardata, beccheggio,
  rollio.
- Lo **specchio** si fa girando l'immagine, non la proiezione (il verso dei
  triangoli).
- Il terreno: **una selezione per tutte le viste**, vince la più esigente.
- Ogni vista ridisegna la scena: più canali veri vogliono più macchine.
