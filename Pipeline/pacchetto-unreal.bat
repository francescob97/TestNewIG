@echo off
rem =============================================================================
rem  pacchetto-unreal.bat -- Il progetto Unreal con un database costruito, da
rem  portare su un'altra macchina: al Play il database si apre da solo.
rem
rem    pacchetto-unreal                          chiede il database e dove
rem    pacchetto-unreal esempio F:\GeoWorld-Unreal
rem    pacchetto-unreal esempio F:\GeoWorld-Unreal --no-binaries
rem
rem  Nella destinazione:
rem    TestNewIG.uproject, Config, Source, Plugins   il progetto
rem    Binaries\ (anche dei plugin)                  compilati: con la stessa
rem                                                  versione di Unreal si apre
rem                                                  senza compilare
rem    Database\<profilo>\                           il database costruito
rem                                                  (senza intermedi e log)
rem  e in Config\DefaultGame.ini DatabaseOnStart=Database/<profilo>: un
rem  percorso relativo alla cartella del progetto, quindi il pacchetto si
rem  mette dove si vuole. La pipeline non c'e' (--with-pipeline per metterla).
rem
rem  Rilanciarlo aggiorna solo quello che e' cambiato.
rem  Tutto il giro: docs\tre-macchine.md
rem
rem  NOTA. Niente blocchi fra parentesi con dentro dei percorsi (vedi
rem  geoworld.bat): si va avanti a etichette e goto.
rem =============================================================================
setlocal EnableExtensions

set "GEO_HOME=%~dp0"
set "PK_PROFILE=%~1"
set "PK_DEST=%~2"
set "PK_LAST=%GEO_HOME%dati\ultimo_profilo.txt"
set "PK_DEFAULT=esempio"
set "PK_EXIT=0"
if exist "%PK_LAST%" set /p PK_DEFAULT=<"%PK_LAST%"

if defined PK_PROFILE goto :have_profile
echo.
echo  Il progetto Unreal con un database costruito, per un'altra macchina.
echo.
echo  Quale database? (Invio = %PK_DEFAULT%)
set "PK_PROFILE=%PK_DEFAULT%"
set /p "PK_PROFILE=  > "

:have_profile
set "PK_PROFILE=%PK_PROFILE:"=%"
set "PK_PROFILE=%PK_PROFILE: =%"
if defined PK_DEST goto :have_destination
echo  Dove? (es. F:\GeoWorld-Unreal)
set /p "PK_DEST=  > "
if not defined PK_DEST goto :end

:have_destination
set "PK_DEST=%PK_DEST:"=%"
echo.
call "%GEO_HOME%geoworld.bat" pacchetto-unreal "%PK_PROFILE%" "%PK_DEST%" %3 %4 %5 %6 %7 %8 %9
if errorlevel 1 goto :failed

echo.
echo  ==========================================================================
echo   Fatto. Sull'altra macchina: doppio clic su
echo.
echo     %PK_DEST%\TestNewIG.uproject
echo.
echo   e Play: il database '%PK_PROFILE%' si apre da solo.
echo  ==========================================================================
goto :end

:failed
echo.
echo  [pacchetto-unreal] Non e' andato: l'errore e' qui sopra. Se il database
echo  [pacchetto-unreal] non e' costruito: costruisci-database.bat %PK_PROFILE%
set "PK_EXIT=1"
goto :end

:end
echo.
if not defined GEO_NO_PAUSE pause
endlocal & exit /b %PK_EXIT%
