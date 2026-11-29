@echo off
rem =============================================================================
rem  trasferisci.bat -- Copia GeoWorld in un'altra cartella: la chiavetta, o
rem  dalla chiavetta al disco della macchina che costruisce (anche senza
rem  internet). Solo quello che manca o e' cambiato; non cancella niente.
rem
rem    trasferisci E:\GeoWorld                  dalla macchina alla chiavetta
rem    E:\GeoWorld\Pipeline\trasferisci D:\GeoWorld
rem                                             dalla chiavetta al disco
rem    trasferisci E:\GeoWorld --database esempio   anche un database costruito
rem    trasferisci E:\GeoWorld --dry-run            dice cosa copierebbe
rem
rem  L'origine e' la cartella di GeoWorld da cui lo si lancia. Porta:
rem    - il progetto: codice, Unreal, documenti (senza Binaries, Intermediate,
rem      Saved, .git: --with-binaries per i Binaries);
rem    - l'ambiente Python, pronto: dall'altra parte non c'e' niente da
rem      scaricare (per lui la copia e' esatta: una versione vecchia non resta);
rem    - il kit (Pipeline\kit) per ricrearlo senza rete, se servisse;
rem    - i dati scaricati (Pipeline\dati; --no-data per lasciarli).
rem  I database costruiti (Pipeline\dataset) no, se non chiesti.
rem
rem  Prima conta e guarda lo spazio libero, poi copia. Un file piu' nuovo
rem  nella destinazione non si tocca (e lo dice): forse e' la direzione
rem  sbagliata. La chiavetta: exFAT o NTFS (FAT32 non tiene file oltre i 4 GB).
rem
rem  Doppio clic: chiede dove (Invio = l'ultima volta).
rem  Tutto il giro: docs\tre-macchine.md
rem
rem  NOTA. Niente blocchi fra parentesi con dentro dei percorsi (vedi
rem  geoworld.bat): si va avanti a etichette e goto.
rem =============================================================================
setlocal EnableExtensions

set "GEO_HOME=%~dp0"
set "TR_DEST=%~1"
set "TR_LAST=%GEO_HOME%ultima_destinazione.txt"
set "TR_DEFAULT="
set "TR_EXIT=0"
if exist "%TR_LAST%" set /p TR_DEFAULT=<"%TR_LAST%"
for %%I in ("%GEO_HOME%..") do set "TR_FROM=%%~fI"

if defined TR_DEST goto :have_destination
echo.
echo  Copia GeoWorld (progetto, ambiente Python, dati scaricati) in un'altra
echo  cartella: la chiavetta, o dalla chiavetta al disco. Solo il cambiato.
echo.
echo  Da: "%TR_FROM%"
if defined TR_DEFAULT echo  Dove? (Invio = %TR_DEFAULT%)
if not defined TR_DEFAULT echo  Dove? (es. E:\GeoWorld sulla chiavetta, D:\GeoWorld dalla chiavetta)
set "TR_DEST=%TR_DEFAULT%"
set /p "TR_DEST=  > "
if not defined TR_DEST goto :end

:have_destination
set "TR_DEST=%TR_DEST:"=%"
>"%TR_LAST%" echo %TR_DEST%
echo.
call "%GEO_HOME%geoworld.bat" trasferisci "%TR_DEST%" %2 %3 %4 %5 %6 %7 %8 %9
if errorlevel 1 goto :failed

echo.
echo  ==========================================================================
echo   Fatto. Se "%TR_DEST%" e' la chiavetta, sulla macchina che costruisce
echo   (anche senza internet):
echo.
echo     1. %TR_DEST%\Pipeline\trasferisci.bat D:\GeoWorld
echo     2. D:\GeoWorld\Pipeline\costruisci-database.bat
echo.
echo   Se e' gia' il disco della macchina che costruisce, basta:
echo.
echo     %TR_DEST%\Pipeline\costruisci-database.bat
echo  ==========================================================================
goto :end

:failed
echo.
echo  [trasferisci] La copia si e' fermata: l'errore e' qui sopra. Rilancia:
echo  [trasferisci] riprende, copiando solo quello che manca.
set "TR_EXIT=1"
goto :end

:end
echo.
if not defined GEO_NO_PAUSE pause
endlocal & exit /b %TR_EXIT%
