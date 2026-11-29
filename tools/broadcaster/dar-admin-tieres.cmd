@echo off
rem WE Camp broadcaster - da ao usuario "tieres" privilegios de administrador.
rem Clique com o botao direito > "Executar como administrador" (ou dois cliques:
rem o script pede a elevacao sozinho). Detalhes em dar-admin-tieres.ps1.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0dar-admin-tieres.ps1"
