@echo off
title Simulateur Icom IC-705 — Open705 by Sebradio
cd /d "%~dp0"
python open705_simulator.py
if errorlevel 1 pause
