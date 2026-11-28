# HLA — GeoWorld in una federazione: decisioni e motivazioni

> Il racconto per chi impara è in `docs/manuale/24-hla.md`; come provarlo in
> `docs/hla-verifica.md`. DIS (che l'RPR-FOM ricalca) è in `docs/dis-design.md`.

## 1. Che cosa fa, e perché è diverso dagli altri

HLA (IEEE 1516-2010, "HLA Evolved") non è un formato di pacchetti: è
un'**architettura**. I simulatori (i **federati**) non si parlano fra loro, ma
attraverso un **RTI** (Run-Time Infrastructure), un programma di terze parti:
Pitch pRTI, MÄK RTI, OpenRTI (libero), Portico. Che cosa esiste (oggetti,
attributi, interazioni) lo dice il **FOM**; per le simulazioni militari è
l'**RPR-FOM 2.0** (SISO-STD-001): DIS rifatto in HLA, con gli stessi numeri.

GeoWorld, come federato:

- si **abbona** a `BaseEntity.PhysicalEntity` e `Platform` (le luci) e alle
  interazioni `WeaponFire` e `MunitionDetonation`: le entità degli altri
  federati diventano entità del registro (come DIS, CIGI, la memoria
  condivisa), gli spari eventi;
- **pubblica** (se glielo si chiede) la camera come un oggetto Platform, con
  le soglie di DIS.

## 2. Il nodo: l'RTI

Un RTI ha le sue intestazioni (`RTI/RTI1516.h`, l'API C++ dello standard), le
sue librerie e le sue DLL. **Nessuno deve aver bisogno di un RTI per
compilare GeoWorld** (`fase7-design.md`, sezione 9). Quindi:

| Pezzo | Dove | Con o senza RTI |
|---|---|---|
| la codifica di IEEE 1516.2 | `GeoEntities/Public/Hla/HlaEncoding.h` | puro, sempre |
| l'RPR-FOM 2.0: strutture, traduttore, codifica per pubblicare | `GeoEntities/Public/Hla/RprFom.h` | puro, sempre; provato senza RTI |
| il federato (connect, join, subscribe, evoke, reflect...) | `GeoHla/Private/GeoHlaFederate.cpp` | solo con `WITH_GEOWORLD_HLA=1` |
| il subsystem, i comandi, la riga del riquadro | `GeoHla` | sempre (senza RTI i comandi dicono che manca) |

`GeoHla.Build.cs` cerca l'RTI nella variabile d'ambiente **`GEOWORLD_HLA_RTI`**
(una cartella con `include/RTI/RTI1516.h` o `include/rti1516e/RTI/RTI1516.h`,
`lib/`, `bin/`); le librerie si dicono con **`GEOWORLD_HLA_LIBS`** (di serie
quelle di OpenRTI: `rti1516e`, `fedtime1516e`; Pitch:
`librti1516e64.lib;libfedtime1516e64.lib`). Senza: il modulo si compila con
`WITH_GEOWORLD_HLA=0` e basta.

**L'alternativa senza RTI nel nostro programma: un gateway.** Ogni RTI
commerciale ha un ponte DIS↔HLA (MÄK VR-Exchange, Pitch Gateway...): la
federazione RPR-FOM esce come DIS, e GeoWorld la ascolta con `geo.Dis.Listen`.
È la strada più semplice, e non chiede di ricompilare.

## 3. La codifica (IEEE 1516.2)

Big-endian, e con gli **allineamenti**: in un record ogni campo comincia a un
multiplo del suo "confine" (1, 2, 4, 8 byte), con zeri in mezzo. In un record
variante il discriminante, l'imbottitura fino al confine dell'alternativa,
l'alternativa. Un array variabile: il numero (32 bit), poi gli elementi
allineati. Una stringa Unicode: il numero dei caratteri (32 bit) e UTF-16
big-endian. Gli allineamenti si contano dall'inizio del valore dell'attributo.

**La differenza con DIS che conta**: Spatial. Il discriminante (l'algoritmo,
un ottetto), **7 byte** di imbottitura (dopo viene un double), la posizione (3
double), IsFrozen (un ottetto), **3 byte** di imbottitura, l'assetto (3 float),
e secondo l'algoritmo velocità, accelerazione, velocità angolari: fermo 48
byte, FP 60, RP 72, RV 84, FV 72.

**Le parti** (ArticulatedParametersArray): il numero, poi 20 byte per parte
(il contatore, la parte a cui è attaccata, il tipo; classe, metrica e valore
separati — in DIS classe e metrica sono sommate — o la stazione e il tipo del
carico). Passano dalla stessa traduzione di DIS (radianti → gradi, z girata).

## 4. Il traduttore

`Hla::FRprTranslator` lavora per **nome** (gli attributi e le interazioni):
le maniglie dell'RTI le converte il federato. Diversamente da DIS:

- **gli attributi arrivano a pezzi**: solo quelli cambiati. Il traduttore li
  accumula per oggetto; un'entità si disegna quando ha tipo e Spatial; un
  aggiornamento senza Spatial (il danno, le luci) passa come aggiornamento
  senza stato (solo l'aspetto);
- **l'identità è l'oggetto**: la chiave è il numero che il federato dà
  all'oggetto scoperto; il nome dell'oggetto serve alle interazioni
  (`FiringObjectIdentifier` è il nome) e come etichetta se manca il Marking;
- **niente timestamp** (l'ordine di arrivo): vale l'arrivo;
- **chi se ne va** lo dice l'RTI (`removeObjectInstance`); un federato caduto
  senza dimettersi però lascia i suoi oggetti: dopo **30 s** di silenzio li si
  toglie lo stesso. Il battito al registro ogni secondo, come DIS;
- IsFrozen → algoritmo fermo e l'aspetto "fermo"; le luci arrivano da
  Platform (`LandingLightsOn`...), il danno da `DamageState` (enumerato a 32
  bit), fumo e fiamme da booleani (un ottetto; si accetta anche un intero più
  lungo, se un FOM li dichiara così).

## 5. Il federato

Il modello delle chiamate è **evocato** (`HLA_EVOKED`): l'RTI chiama il
federato solo dentro `evokeMultipleCallbacks`, sul thread del federato. Così
l'ambasciatore dell'RTI e il traduttore hanno un solo proprietario e non
servono lucchetti. Il thread:

1. `connect` (con il "local settings designator", `geo.Hla.Join ... rti://host`),
   `createFederationExecution` (se c'è già, va bene), `joinFederationExecution`;
2. le maniglie per nome (quelle che il FOM non ha si saltano e si dicono in
   `geo.Hla.Status`), `subscribeObjectClassAttributes` per PhysicalEntity e
   Platform, `subscribeInteractionClass` per gli spari;
3. a ogni oggetto scoperto chiede subito gli attributi
   (`requestAttributeValueUpdate`: il tipo e il nome altrimenti arriverebbero
   solo al prossimo invio);
4. pubblica la camera quando il game thread gli passa i valori
   (`registerObjectInstance` la prima volta, poi `updateAttributeValues`);
5. all'uscita: `deleteObjectInstance`, `resignFederationExecution`, prova a
   distruggere la federazione (se era l'ultimo), `disconnect`.

## 6. Pubblicare

La stessa decisione di DIS (`Dis::FPublisher::Decide`, ora separata dalla
scrittura della PDU): 1 m, 3 gradi, 5 s. **Tutti** gli attributi la prima
volta, al battito e quando cambia l'aspetto; altrimenti **solo Spatial**
(l'RPR-FOM manda solo quello che cambia). L'identità (id, tipo, nome) è quella
delle impostazioni di DIS.

## 7. Rischi (scritti senza un RTI)

- **La codifica** è scritta dalla norma e provata solo con byte scritti a mano
  dagli stessi che hanno scritto il codice: per DIS c'era open-dis, per HLA no.
  Un allineamento letto male si vedrebbe al primo Spatial vero (le entità in
  posti assurdi): `geo.Hla.Status` conta i valori illeggibili.
- **L'RPRboolean** è un ottetto nell'RPR-FOM 2.0; il traduttore accetta anche
  quattro byte, ma ne pubblica uno.
- **Il codice del federato non è mai stato compilato** (né qui né altrove):
  le intestazioni degli RTI hanno ancora le specifiche di eccezione
  `throw (X)` del C++ di prima del 2017 (avviso 5040 di MSVC, spento attorno
  all'include); le firme delle chiamate di `NullFederateAmbassador` cambiano
  appena fra un RTI e l'altro.

## 8. Che cosa manca

- la gestione del tempo (federati regolati e vincolati, LogicalTime): oggi
  solo l'ordine di arrivo;
- `IsPartOf` e `RelativeSpatial` (gli oggetti agganciati), le altre classi
  dell'RPR (Lifeform con i suoi stati, i sensori, le emissioni, la radio);
- il MOM (sapere chi c'è nella federazione), la sincronizzazione, il salvataggio;
- la prova con un RTI e una federazione **veri**.
