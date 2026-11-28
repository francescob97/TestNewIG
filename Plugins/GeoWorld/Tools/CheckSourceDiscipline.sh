#!/usr/bin/env bash
# =============================================================================
#  Controlli strutturali sul sorgente di GeoWorld.
#
#  Verifica due regole di progetto che nessun compilatore puo' imporre:
#
#   REGOLA 1 - Lo strato puro e' davvero puro.
#     Niente include di Unreal Engine negli strati puri di GeoCore (Geo/) e
#     GeoTiles (Tiles/).
#
#   REGOLA 2 - Nessun parametro nasconde un membro.
#     Unreal compila con lo shadowing come ERRORE, non come avvertimento:
#     e' un file che non compila, non uno stile discutibile. Il controllo sta
#     in CheckShadowedParameters.py.
#
#   REGOLA 3 - Nessun simbolo pubblico invisibile agli altri moduli.
#     In Unreal ogni modulo e' una DLL: un simbolo definito in un .cpp non e'
#     visibile fuori se non esportato. Lo strato puro e' quindi header-only.
#     Il controllo sta in CheckModuleExports.py.
#
#   REGOLA 4 - La conversione metri <-> unita' Unreal avviene in un punto solo.
#     Il fattore 100 puo' comparire solo in GeoUnits.h (dove e' definito) e
#     dentro FGeoreference (dove viene applicato).
#
#     Un 100 che NON e' una conversione di unita' (una percentuale, per esempio)
#     si annota con il marcatore "non-unita" sulla stessa riga. La regola resta
#     stretta e le eccezioni restano visibili con un grep, invece di allentare
#     il controllo fino a renderlo inutile.
#
#   REGOLA 5 - I tipi FAutoConsoleCommand* esistono nel motore.
#   REGOLA 6 - Il formato di Printf e' un letterale TEXT("...").
#   REGOLA 7 - docs/comandi-unreal.md corrisponde ai comandi nel codice
#     (ListConsoleCommands.py --check).
#
#  Una regola che nessuno controlla decade in tre settimane. Questo script gira
#  in un decimo di secondo: mettilo in CI.
#
#  Uso:  ./Plugins/GeoWorld/Tools/CheckSourceDiscipline.sh
# =============================================================================
set -uo pipefail

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/../Source" && pwd)"
FAILURES=0

echo "== Regola 1: lo strato puro non deve conoscere Unreal =="
PURE_DIRS=(
	"$SRC/GeoCore/Public/Geo"
	"$SRC/GeoTiles/Public/Tiles"
	"$SRC/GeoRender/Public/Quadtree"
	"$SRC/GeoRender/Public/Mesh"
	"$SRC/GeoRender/Public/Imagery/ImageryMapping.h"
	"$SRC/GeoEntities/Public/Entities"
	"$SRC/GeoEntities/Public/Models"
	"$SRC/GeoEntities/Public/Cigi"
	"$SRC/GeoEntities/Public/Dis"
	"$SRC/GeoEntities/Public/Hla"
	"$SRC/GeoRender/Public/Views"
)
PURE_VIOLATIONS=$(grep -rn -E '#include[[:space:]]*"(CoreMinimal|Engine/|UObject/|Components/|GameFramework/|Misc/|HAL/|Containers/|Math/|Modules/|Subsystems/)' \
	"${PURE_DIRS[@]}" 2>/dev/null || true)

if [ -n "$PURE_VIOLATIONS" ]; then
	echo "  FALLITO - include di Unreal nello strato puro:"
	echo "$PURE_VIOLATIONS" | sed 's/^/    /'
	FAILURES=$((FAILURES + 1))
else
	echo "  ok - nessun include di Unreal negli strati puri (GeoCore, GeoTiles, Quadtree, Mesh, ImageryMapping, Views, Entities, Models, Cigi, Dis, Hla)"
fi

echo
echo "== Regola 2: nessun parametro nasconde un membro =="
if python3 "$(dirname "${BASH_SOURCE[0]}")/CheckShadowedParameters.py" "$SRC"; then
	:
else
	FAILURES=$((FAILURES + 1))
fi

echo
echo "== Regola 3: nessun simbolo invisibile agli altri moduli =="
if python3 "$(dirname "${BASH_SOURCE[0]}")/CheckModuleExports.py" "$SRC"; then
	:
else
	FAILURES=$((FAILURES + 1))
fi

echo
echo "== Regola 4: il fattore metri->unita' vive in un punto solo =="
# Cerca il fattore 100 usato come conversione di unita', escludendo i due file
# autorizzati. Le percentuali, gli indici e i "1000.0" (km->m) non ci interessano.
UNIT_VIOLATIONS=$(grep -rn -E '(\*[[:space:]]*100\.0*[^0-9]|100\.0*[[:space:]]*\*|/[[:space:]]*100\.0*[^0-9])' \
	--include='*.h' --include='*.cpp' "$SRC" 2>/dev/null \
	| grep -v 'GeoUnits\.h' \
	| grep -v 'Georeference\.h' \
	| grep -v '//' \
	| grep -v 'non-unita' \
	|| true)

if [ -n "$UNIT_VIOLATIONS" ]; then
	echo "  FALLITO - conversione di unita' fuori da GeoUnits.h / Georeference.h:"
	echo "$UNIT_VIOLATIONS" | sed 's/^/    /'
	echo "    -> usare GeoWorld::Units::MetersToUu / UuToMeters"
	FAILURES=$((FAILURES + 1))
else
	echo "  ok - nessuna conversione di unita' sparsa nel codice"
fi

# =============================================================================
#  Regola 5: i tipi di comando console devono esistere davvero
#
#  PERCHE'. Qui non c'e' Unreal e non si compila: un nome di tipo inventato
#  arriva fino alla macchina Windows e costa un giro intero. E' gia' successo
#  con FAutoConsoleCommandWithArgs, che sembra ovvio che esista e invece no.
#  Questi sono i sei tipi che il motore definisce in IConsoleManager.h.
# =============================================================================
echo
echo "== Regola 5: i tipi FAutoConsoleCommand* esistono nel motore =="

KNOWN_COMMANDS='FAutoConsoleCommand|FAutoConsoleCommandWithWorld|FAutoConsoleCommandWithWorldAndArgs|FAutoConsoleCommandWithOutputDevice|FAutoConsoleCommandWithArgsAndOutputDevice|FAutoConsoleCommandWithWorldArgsAndOutputDevice'

# I commenti sono esclusi prima di estrarre i nomi: questa stessa regola cita
# per nome il tipo inesistente, e una regola che fallisce sulla propria
# spiegazione e' una regola che si finisce per disattivare.
BAD_COMMANDS=$(grep -rh -E 'FAutoConsoleCommand[A-Za-z]*' \
	--include='*.h' --include='*.cpp' "$SRC" 2>/dev/null \
	| grep -v -E '^[[:space:]]*(//|\*|/\*)' \
	| grep -o -E 'FAutoConsoleCommand[A-Za-z]*' \
	| sort -u \
	| grep -v -x -E "$KNOWN_COMMANDS" \
	|| true)

# Stessa trappola, altro nome: i delegati devono corrispondere al tipo scelto.
KNOWN_DELEGATES='FConsoleCommandDelegate|FConsoleCommandWithArgsDelegate|FConsoleCommandWithWorldDelegate|FConsoleCommandWithWorldAndArgsDelegate|FConsoleCommandWithOutputDeviceDelegate|FConsoleCommandWithArgsAndOutputDeviceDelegate|FConsoleCommandWithWorldArgsAndOutputDeviceDelegate'

BAD_DELEGATES=$(grep -rh -E 'FConsoleCommand[A-Za-z]*Delegate' \
	--include='*.h' --include='*.cpp' "$SRC" 2>/dev/null \
	| grep -v -E '^[[:space:]]*(//|\*|/\*)' \
	| grep -o -E 'FConsoleCommand[A-Za-z]*Delegate' \
	| sort -u \
	| grep -v -x -E "$KNOWN_DELEGATES" \
	|| true)

if [ -n "$BAD_COMMANDS" ] || [ -n "$BAD_DELEGATES" ]; then
	echo "  FALLITO - tipi di comando o delegato console inesistenti:"
	[ -n "$BAD_COMMANDS" ] && echo "$BAD_COMMANDS" | sed 's/^/    /'
	[ -n "$BAD_DELEGATES" ] && echo "$BAD_DELEGATES" | sed 's/^/    /'
	echo "    -> comandi validi:"
	echo "$KNOWN_COMMANDS" | tr '|' '\n' | sed 's/^/       /'
	echo "    -> delegati validi:"
	echo "$KNOWN_DELEGATES" | tr '|' '\n' | sed 's/^/       /'
	FAILURES=$((FAILURES + 1))
else
	echo "  ok - tutti i tipi di comando e delegato console sono quelli del motore"
fi

echo
echo "== Regola 6: il formato di Printf e' un letterale TEXT(\"...\") =="
# Da UE 5.5 FString::Printf controlla il formato IN COMPILAZIONE, e vuole un
# letterale. "Printf(bNuovo ? TEXT(\"a %s\") : TEXT(\"b %s\"), X)" non compila:
# C2664, "cannot convert argument 1 from 'const wchar_t *'". E' successo con
# M_GeoRoad. Si cerca ogni Printf( il cui primo argomento, anche a capo, non
# comincia con TEXT(.
BAD_PRINTF=$(grep -rlPz --include='*.h' --include='*.cpp' 'Printf\(\s*+(?!TEXT\()' "$SRC" 2>/dev/null || true)
if [ -n "$BAD_PRINTF" ]; then
	echo "  FALLITO - Printf con un formato che non e' un letterale TEXT(...):"
	echo "$BAD_PRINTF" | sed 's/^/    /'
	FAILURES=$((FAILURES + 1))
else
	echo "  ok - ogni Printf ha un formato letterale"
fi

echo
echo "== Regola 7: l'elenco dei comandi console e' aggiornato =="
# docs/comandi-unreal.md si genera dal codice (ListConsoleCommands.py): un
# comando aggiunto o cambiato senza rifare l'elenco lo lascerebbe indietro,
# come era successo alla lista scritta a mano di geo.Help (25 comandi su 96).
if ! python3 "$(dirname "${BASH_SOURCE[0]}")/ListConsoleCommands.py" --check; then
	FAILURES=$((FAILURES + 1))
fi

echo
echo "== Regola 8: nessun nome che in Unreal o in windows.h e' una macro =="
# PI, DELTA, check, TEXT, near, far...: qui sono nomi, nel motore il
# preprocessore li sostituisce (GltfReader.h: "size_t PI = 0" diventava
# "size_t (3.14f) = 0", C2106).
if ! python3 "$(dirname "${BASH_SOURCE[0]}")/CheckEngineMacroNames.py"; then
	FAILURES=$((FAILURES + 1))
fi

echo
echo "== Regola 9: la build unity (collisioni, nomi globali nascosti, include mancanti) =="
UNITY_LOG="$(mktemp)"
if ! python3 "$(dirname "${BASH_SOURCE[0]}")/CheckUnityCollisions.py" > "$UNITY_LOG" 2>&1; then
	sed 's/^/  /' "$UNITY_LOG"
	FAILURES=$((FAILURES + 1))
else
	echo "  ok - $(tail -1 "$UNITY_LOG" | tr 'A-Z' 'a-z')"
fi
rm -f "$UNITY_LOG"

echo
if [ "$FAILURES" -eq 0 ]; then
	echo "TUTTI I CONTROLLI SUPERATI"
	exit 0
else
	echo "$FAILURES CONTROLLO/I FALLITO/I"
	exit 1
fi
