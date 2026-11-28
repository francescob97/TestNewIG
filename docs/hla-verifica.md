# HLA — come provarlo

> Le decisioni sono in `docs/hla-design.md`; il racconto per chi impara in
> `docs/manuale/24-hla.md`.

## 0. Cosa è già provato qui, senza Unreal e senza RTI

**C++** (`geohla_tests`, 23 controlli):

1. **la codifica di base**: un ottetto e poi un double all'offset 8, un ottetto
   e poi un float al 20, sedici bit al 24 (i byte scritti a mano); riletti con
   gli stessi salti; leggere oltre la fine resta un errore; la stringa Unicode
   (il numero, poi UTF-16 big-endian; l'accento va e torna);
2. **Spatial**: un FPW scritto a mano byte per byte (60 byte, con le due
   imbottiture) letto e riscritto uguale; le misure delle alternative (48, 60,
   72, 84, 72); RVB con IsFrozen al byte 32; troncato rifiutato;
3. **gli altri attributi**: ArticulatedParametersArray a mano (44 byte: classe e
   metrica separate), riscritto uguale e passato al rig (0,5 rad = 28,65
   gradi; il carico sulla stazione 1); Marking; i booleani di uno e di quattro
   byte; DamageState; EntityIdentifier ed EntityType come DIS;
4. **il traduttore**: senza Spatial si aspetta; l'aereo con il nome, la
   fazione, RVB con l'accelerazione riportata nel mondo, le luci, il tempo
   d'arrivo; solo il danno (con fumo e fiamme): un aggiornamento senza stato;
   solo Spatial e fermo: algoritmo fermo e il nome di prima; il battito,
   removeObjectInstance, il carro che prende il nome dell'oggetto e si appoggia,
   i 30 s di un federato caduto, Spatial illeggibile contato e detto una volta;
5. **le interazioni**: WeaponFire con chi spara per nome d'oggetto, il
   bersaglio sconosciuto, dove, la velocità, la gittata; MunitionDetonation;
   le altre ignorate;
6. **pubblicare**: tutti gli attributi o solo Spatial; riletti dal traduttore
   (posizione, assetto, velocità, l'accelerazione RVB).

Le mutazioni provate (gli allineamenti, i campi delle alternative e il loro
ordine, classe + metrica, l'accelerazione nel mondo, IsFrozen, l'aggiornamento
senza stato, i 30 s, il nome dell'oggetto, il bersaglio, il fumo, l'UTF-8)
fanno fallire almeno un controllo; due (l'allineamento esplicito prima della
posizione e prima di ogni parte) sono equivalenti: le letture dei double e
degli interi si allineano già da sole.

**Quello che manca**: un confronto con un'altra implementazione (per DIS
c'era open-dis) e un RTI vero. La prima federazione è la prova.

## 1. In Unreal, senza RTI

1. Compila: il modulo nuovo `GeoHla` c'è sempre.
2. `geo.Hla.Status`: "GeoWorld è compilato SENZA un RTI...". `geo.Hla.Join`:
   lo stesso, in rosso. Nient'altro cambia.
3. **Con un gateway** DIS↔HLA (quello del proprio RTI): la federazione esce
   come DIS, `geo.Dis.Listen` (capitolo 23) la fa vedere.

## 2. Con un RTI (OpenRTI, Pitch, MÄK)

1. Installa l'RTI e imposta **`GEOWORLD_HLA_RTI`** sulla sua cartella (quella
   con `include/` e `lib/`); per Pitch anche
   `GEOWORLD_HLA_LIBS=librti1516e64.lib;libfedtime1516e64.lib`. Rigenera i file
   del progetto e ricompila: nel log di compilazione nessun "HLA spento".
2. Avvia l'RTI (OpenRTI: `rtinode`; Pitch: il CRC) e prendi i file XML
   dell'**RPR-FOM 2.0** (SISO-STD-001-2015, gratuiti dal SISO).
3. Play, poi
   `geo.Hla.Join RPR "D:/FOM/RPR-Base_v2.0.xml;D:/FOM/RPR-Physical_v2.0.xml;..." rti://localhost`
   (OpenRTI; Pitch: `crcAddress=localhost:8989`).
4. `geo.Hla.Status`: "(dentro)", il FOM che manca (se manca qualcosa).
5. Un altro federato che pubblica entità RPR (il generatore del proprio RTI,
   un VR-Forces...): le entità compaiono in `geo.Entities.List` con la
   sorgente "HLA 'RPR'". Se compaiono in posti assurdi: la codifica di Spatial
   (sezione 3 del design) è il primo indiziato.
6. `geo.Hla.Publish 1`: la camera diventa un oggetto Platform, che gli altri
   federati vedono.

## 3. Rischi di compilazione

| Dove | Rischio |
|---|---|
| `#include <RTI/RTI1516.h>` | le specifiche `throw (X)` (avviso 5040 spento), le macro dell'RTI contro quelle di Unreal |
| `NullFederateAmbassador` | le firme di `discoverObjectInstance`, `reflectAttributeValues`, `receiveInteraction` (con e senza LogicalTime) |
| `bEnableExceptions` | il modulo usa le eccezioni dell'RTI: senza, non compila |
| le DLL dell'RTI | copiate da `bin/` accanto all'eseguibile; se l'RTI le mette altrove, il Play non parte |
