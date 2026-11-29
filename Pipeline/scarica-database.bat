@echo off
rem =============================================================================
rem  scarica-database.bat -- Scarica i dati di un database GeoWorld (o quelli
rem  cambiati dall'ultima volta). Il primo dei due bat: poi costruisci-database.
rem
rem  Tre modi di usarlo:
rem    - doppio clic: elenca i profili (esempio, torino, le regioni, italia) e
rem      chiede quale (Invio = l'ultimo usato);
rem    - da riga di comando:   scarica-database italia
rem    - con altre opzioni:    scarica-database italia --skip ortofoto
rem
rem  Scarica in Pipeline\dati, condiviso fra i database:
rem    copernicus\  Copernicus DEM GLO-30
rem    osm\         OpenStreetMap (Geofabrik)
rem    mare\        i poligoni del mare
rem    worldcover\  ESA WorldCover 10 m
rem    sentinel\    le scene Sentinel-2, senza nuvole
rem
rem  RILANCIARLO E' SICURO, ed e' il modo di aggiornare: riscarica solo quello
rem  che sul server e' cambiato (OpenStreetMap e il mare cambiano ogni giorno;
rem  DEM, WorldCover e le scene di un anno no). Interrotto? Rilancialo: riprende.
rem  Non chiede niente dopo il profilo: si puo' lanciare e andare via.
rem  Gli stadi indipendenti vanno in parallelo (tre alla volta: --parallel N
rem  per cambiarlo, --parallel 1 per uno alla volta); i dettagli di ognuno
rem  in dataset\<profilo>\log_<stadio>.txt.
rem
rem  Usa geoworld.bat: la prima volta prepara anche l'ambiente (5-15 minuti).
rem
rem  NOTA. Niente blocchi fra parentesi con dentro dei percorsi (vedi
rem  geoworld.bat): si va avanti a etichette e goto.
rem =============================================================================
setlocal EnableExtensions

set "GEO_HOME=%~dp0"
set "DB_PROFILE=%~1"
set "DB_DATA=%GEO_HOME%dati"
set "DB_LAST=%GEO_HOME%dati\ultimo_profilo.txt"
set "DB_DEFAULT=esempio"
set "DB_EXIT=0"
if exist "%DB_LAST%" set /p DB_DEFAULT=<"%DB_LAST%"

if defined DB_PROFILE goto :have_profile
echo.
echo  Scarica i dati liberi per un database GeoWorld (o quelli cambiati).
echo.
call "%GEO_HOME%geoworld.bat" database --list-profiles
echo.
echo  Quale profilo? (Invio = %DB_DEFAULT%)
set "DB_PROFILE=%DB_DEFAULT%"
set /p "DB_PROFILE=  > "

:have_profile
set "DB_PROFILE=%DB_PROFILE:"=%"
set "DB_PROFILE=%DB_PROFILE: =%"
if not exist "%DB_DATA%\" mkdir "%DB_DATA%"
>"%DB_LAST%" echo %DB_PROFILE%
set "DB_OUT=%GEO_HOME%dataset\%DB_PROFILE%"

echo.
echo  [scarica-database] profilo:  %DB_PROFILE%
echo  [scarica-database] dati:     "%DB_DATA%"
echo.
call "%GEO_HOME%geoworld.bat" database "%DB_PROFILE%" -o "%DB_OUT%" --data "%DB_DATA%" --phase scarica %2 %3 %4 %5 %6 %7 %8 %9
if errorlevel 1 goto :failed

echo.
echo  ==========================================================================
echo   Dati pronti. Adesso costruisci il database (o quello che e' cambiato):
echo.
echo     costruisci-database.bat %DB_PROFILE%
echo.
echo   (o doppio clic su costruisci-database.bat: propone lo stesso profilo).
echo  ==========================================================================
goto :end

:failed
echo.
echo  [scarica-database] Uno scaricamento si e' fermato: l'errore e' qui sopra
echo  [scarica-database] (e in "%DB_OUT%\log.txt"). Rilancia: riprende da li'.
set "DB_EXIT=1"
goto :end

:end
echo.
if not defined GEO_NO_PAUSE pause
endlocal & exit /b %DB_EXIT%
