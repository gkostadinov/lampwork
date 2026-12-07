@echo off
rem SPDX-License-Identifier: Apache-2.0
rem The Lampwork command line (tools\lampwork) on Windows: put this folder on PATH. It runs the py launcher's
rem Python 3 when there is one, else python; PYTHON picks another.
setlocal
set "LAMPWORK_PY=python"
where py >nul 2>nul && set "LAMPWORK_PY=py -3"
if defined PYTHON set "LAMPWORK_PY=%PYTHON%"
%LAMPWORK_PY% "%~dp0..\tools\lampwork" %*
exit /b %ERRORLEVEL%
