@echo off
rem =============================================================================
rem  costruisci-database.bat -- Costruisce un database GeoWorld (o gli strati
rem  cambiati dall'ultima volta). Il secondo dei due bat: prima scarica-database.
rem
rem  Tre modi di usarlo:
rem    - doppio clic: chiede il profilo (Invio = l'ultimo scaricato);
rem    - da riga di comando:   costruisci-database italia
rem    - con altre opzioni:    costruisci-database italia --skip ortofoto
rem
rem  Costruisce in Pipeline\dataset\<profilo> tutti gli strati: terreno,
rem  ortofoto, strade, acqua, vegetazione, edifici, materiali (i sensori); li
rem  verifica e scrive database.json.
rem
rem  RILANCIARLO E' SICURO: ogni strato ricorda con che dati e' stato fatto.
rem  Se non sono cambiati si salta; se sono cambiati (un OpenStreetMap nuovo)
rem  si rifa' da capo, con chi ci si appoggia (strade, acqua, edifici,
rem  materiali; il terreno no). Interrotto? Rilancialo: riprende.
rem  Non chiede niente dopo il profilo: si puo' lanciare e andare via.
rem  Gli stadi indipendenti vanno in parallelo (tre alla volta: --parallel N
rem  per cambiarlo, --parallel 1 per uno alla volta); i dettagli di ognuno
rem  in dataset\<profilo>\log_<stadio>.txt.
rem
rem  Alla fine mette negli appunti il comando per Unreal:
rem      geo.Database.Open "...\dataset\<profilo>"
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
echo  Costruisce un database GeoWorld dai dati scaricati (o gli strati cambiati).
echo.
call "%GEO_HOME%geoworld.bat" database --list-profiles
echo.
echo  Quale profilo? (Invio = %DB_DEFAULT%)
set "DB_PROFILE=%DB_DEFAULT%"
set /p "DB_PROFILE=  > "

:have_profile
set "DB_PROFILE=%DB_PROFILE:"=%"
set "DB_PROFILE=%DB_PROFILE: =%"
set "DB_OUT=%GEO_HOME%dataset\%DB_PROFILE%"

echo.
echo  [costruisci-database] profilo:  %DB_PROFILE%
echo  [costruisci-database] database: "%DB_OUT%"
echo.
call "%GEO_HOME%geoworld.bat" database "%DB_PROFILE%" -o "%DB_OUT%" --data "%DB_DATA%" --phase costruisci %2 %3 %4 %5 %6 %7 %8 %9
if errorlevel 1 goto :failed

rem --- il comando per Unreal, negli appunti ---------------------------------------
for %%I in ("%DB_OUT%") do set "DB_OUT_FULL=%%~fI"
set "DB_UNREAL=geo.Database.Open "%DB_OUT_FULL%""
powershell -NoProfile -Command "Set-Clipboard -Value $env:DB_UNREAL" >nul 2>&1
echo.
echo  ==========================================================================
echo   Fatto. In Unreal (Play) apri la console (tasto ~), incolla con Ctrl+V e
echo   Invio:
echo.
echo     %DB_UNREAL%
echo.
echo   (e' gia' negli appunti). Apre tutti gli strati e porta la camera a 6 km
echo   sopra l'area. Per aprirlo da solo a ogni Play: Project Settings, Plugins,
echo   GeoWorld, Database On Start = la cartella qui sopra.
echo.
echo   Per un'altra macchina (il progetto e il database, che si apre da solo):
echo     pacchetto-unreal.bat %DB_PROFILE% F:\GeoWorld-Unreal
echo  ==========================================================================
goto :end

:failed
echo.
echo  [costruisci-database] Uno stadio si e' fermato: l'errore e' qui sopra (e in
echo  [costruisci-database] "%DB_OUT%\log.txt"). Se dice che mancano dei dati:
echo  [costruisci-database] scarica-database.bat %DB_PROFILE%. Poi rilancia: riprende.
set "DB_EXIT=1"
goto :end

:end
echo.
if not defined GEO_NO_PAUSE pause
endlocal & exit /b %DB_EXIT%
