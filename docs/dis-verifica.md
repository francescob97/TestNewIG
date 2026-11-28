# DIS — come provarlo

> Le decisioni sono in `docs/dis-design.md`; il racconto per chi impara in
> `docs/manuale/23-dis.md`.

## 0. Cosa è già provato qui, senza Unreal

**C++** (`geodis_tests`, 41 controlli):

1. **le PDU**: Entity State di 144 byte + 16 per parametro, i byte
   dell'intestazione e dell'id, la parte articolata scritta a mano
   (`00 00 00 00 | 00 00 10 0B | 3F 06 0A 92 | 00 00 00 00`: 30 gradi in
   radianti), la parte agganciata, andata e ritorno; Entity State Update;
   rifiutate le PDU corte, di versione 3, troncate, con troppi parametri; un
   tipo che non leggiamo è valido;
2. **i testi** dei comandi: il tipo (`1.2.105.1`) e l'id (`1:3001:7`), e quelli
   sbagliati;
3. **il timestamp**: 31 bit di 3600/2³¹ s e il bit "assoluto", le ore in più,
   i secondi negativi;
4. **il traduttore**: la chiave, ECEF così com'è, gli angoli rispetto agli
   assi ECEF, RVW con l'accelerazione nel mondo; l'azimut in radianti → gradi,
   la z girata; i carichi (lo staccato no); andata e ritorno di una velocità
   di elevazione;
5. **l'accelerazione negli assi del corpo**: RVB con ab = 0 in virata stabile
   dà 10 m/s² verso destra; e ritorno; estrapolata, mezzo giro dopo è a un
   diametro (2000,000 m);
6. **il tempo**: due simulatori con orologi diversi nel nostro orologio,
   l'ora che scocca, i timestamp ignorati;
7. **la vita**: il battito al secondo, i 12 s, l'aspetto "disattivata",
   l'Entity State Update per chi non si conosce (si aspetta) e per chi si
   conosce, l'esercitazione sbagliata, le nostre entità, l'aereo che non si
   appoggia;
8. **l'aspetto**: i bit 12-14 per dominio, e ritorno;
9. **pubblicare**: dritti 5 PDU in 20 s; in virata con FPW 45 PDU e l'errore
   massimo di chi ascolta 0,983 m e 2,6 gradi; con RVB 5; ferma che gira su se
   stessa, l'assetto (13 PDU in 4 s); le luci accese subito; la nostra PDU letta
   dal nostro traduttore (posizione, assetto, velocità, accelerazione RVB);
10. **la camera**: velocità e velocità angolari da pose a 60 Hz; dagli assi di
    una camera di Unreal all'orientamento (500 casi, origine a Roma);
11. **open-dis**: le nostre tre PDU e quelle di open-dis sono **gli stessi 344
    byte**; lette e tradotte (il carro avversario al suolo con il danno, il
    fumo, i fari e il motore; lo sparo; la detonazione sul bersaglio).

Le mutazioni provate (gradi, la z, il trasporto, l'orologio, le luci per
dominio, i 12 s, i carichi staccati, l'appoggio, la disattivata, il
bersaglio, gli offset di lettura, lo stato di DIS 7, la gittata, il bit
assoluto, il battito, la soglia d'assetto, l'aspetto, le velocità angolari
della camera, l'alto della camera) fanno fallire almeno un controllo.

**Python** (`tests/test_dis.py`, 11 test): le misure, gli offset, i parametri
a mano, le PDU rotte, il timestamp; le tre PDU uguali al file di open-dis; con
open-dis installato anche open-dis che legge le nostre; la scena (gli angoli e
l'accelerazione nel corpo dell'aereo che vira tornano, ab = 0); un giro vero su
UDP.

## 1. In Unreal: la prova con la rete finta

1. Compila (nuovi: `GeoDisSubsystem`, `GeoDisSource`). Il firewall di Windows:
   rete privata.
2. Play. Console: `geo.Dis.Listen` (porta 3000, esercitazione 1).
3. Fuori: `Pipeline> geoworld demo-dis --to 127.0.0.1` (sulla stessa macchina;
   su un'altra, senza `--to`: broadcast).
4. `geo.Entities.List`: AEREO-1, AEREO-2, ELICOTTERO, AUTO-1..4, CARRO-1 con la
   sorgente "DIS :3000". Gli aerei virano lisci anche se arrivano 5 PDU al
   secondo (l'estrapolazione RVB, RVW, RPW: gli stessi algoritmi del capitolo
   20); le auto stanno sul terreno.
5. Il carro gira la torretta e alza il cannone (se la tabella ha la sua riga e
   il descrittore le parti `"dis": 4096` e `4416`: il carro di Blender le ha).
   Ogni 15 s spara: una riga gialla verso nord-est, e 3 s dopo una sfera
   arancione dove cade. `geo.Dis.Events` le elenca.
6. `geo.Dis.Publish 1`: la rete finta stampa ogni 5 s
   `Entity State 1:3001:1 'GEOWORLD' ...` con la posizione della camera.
   Muovendo la camera piano arriva una PDU ogni 5 s, girandola veloce molte di
   più (`geo.Dis.Status`: l'ultima per "posizione", "assetto", "battito").
7. Fermando la rete: dopo 12 s le entità se ne vanno.

## 2. Che cosa guardare

| Che cosa | Come | Atteso |
|---|---|---|
| L'ordine dei byte | le entità al posto giusto | Torino, non l'oceano |
| Gli angoli | un aereo in virata | il muso sulla rotta, l'ala interna giù |
| Il tempo | `geo.Entities.List`, i rientri saltati | pochi: l'orologio di ogni simulatore è stimato |
| L'appoggio | le auto | sul nostro terreno; `geo.Dis.Clamp 0` le mette a quota 0 del generatore |
| La pubblicazione | la camera ferma | una PDU ogni 5 s ("battito") |
| Le nostre PDU | `geo.Dis.Status` | "nostre" cresce, ma la camera non diventa un'entità da disegnare |

## 3. Rischi di compilazione e di comportamento

| Dove | Rischio |
|---|---|
| `FUdpSocketBuilder::JoinedToGroup`, `WithMulticastLoopback`, `WithMulticastTtl` | i nomi e i tipi (FIPv4Address) |
| `FIPv4Address::Parse`, `.A`, `.Value` | l'ordine dei byte dell'indirizzo |
| due programmi sulla stessa porta | Windows consegna l'unicast a uno solo dei due: per questo `--to 127.0.0.1` va bene solo se il simulatore non ascolta la stessa porta; il broadcast arriva a tutti |
| `PlayerCameraManager->GetCameraRotation` | con una camera che non è quella del pawn, si pubblica quella che si vede |
| `DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams` | i nomi dei parametri non devono essere quelli di altre funzioni del modulo |
