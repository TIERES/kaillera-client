# Ferramentas de compilacao da Jenkins WE Camp no notebook do broadcaster.
# Roda como SYSTEM por tarefa agendada (sobrevive ao fim da sessao SSH), em prioridade BelowNormal.
#   - MSYS2: copia do C:\msys64 do PC do Walter (mesmo compilador e bibliotecas das versoes publicadas),
#     vinda em C:\Jenkins\setup\msys64.tar.gz
#   - Visual Studio 2022 Build Tools: C++ v143 + toolset v142 (o do CI) + Windows 11 SDK 26100
# Espera acabar a transmissao antes de comecar. Log: C:\Jenkins\setup\ferramentas.log
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'   # os filhos herdam
$setup = 'C:\Jenkins\setup'
$log = "$setup\ferramentas.log"
function Log([string]$m) { "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') $m" | Add-Content -Encoding ascii $log }

try {
    Log '== inicio =='
    while (Get-Process retroarch, ffmpeg -ErrorAction SilentlyContinue) {
        Log 'transmissao em andamento; esperando 1 min'
        Start-Sleep 60
    }

    # ---------- MSYS2 ----------
    if (-not (Test-Path 'C:\msys64\usr\bin\bash.exe')) {
        Log 'extraindo MSYS2 em C:\msys64...'
        & tar.exe -xzf "$setup\msys64.tar.gz" -C 'C:\'
        if ($LASTEXITCODE -ne 0) { throw "tar saiu com $LASTEXITCODE" }
        New-Item -ItemType Directory -Force 'C:\msys64\home', 'C:\msys64\tmp', 'C:\msys64\var\cache\pacman\pkg' | Out-Null
        Log 'MSYS2 extraido'
    } else {
        Log 'MSYS2 ja existe'
    }
    $env:MSYSTEM = 'MINGW64'; $env:CHERE_INVOKING = '1'
    # 1a execucao do MSYS2 escreve no stderr; no PS 5.1 isso viraria erro fatal com 'Stop'
    $ErrorActionPreference = 'Continue'
    $gcc = & 'C:\msys64\usr\bin\bash.exe' -lc 'gcc --version | head -1; make --version | head -1; pkg-config --modversion sdl2' 2>&1 | ForEach-Object { "$_" }
    $ErrorActionPreference = 'Stop'
    $gcc | ForEach-Object { Log "  msys2: $_" }

    # ---------- Build Tools ----------
    $msbuild = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe'
    if (-not (Test-Path $msbuild)) {
        Log 'baixando vs_BuildTools.exe...'
        & curl.exe -fsSL --retry 3 -o 'C:\Jenkins\download\vs_BuildTools.exe' 'https://aka.ms/vs/17/release/vs_BuildTools.exe'
        if ($LASTEXITCODE -ne 0) { throw "download do vs_BuildTools saiu com $LASTEXITCODE" }
        $sig = Get-AuthenticodeSignature 'C:\Jenkins\download\vs_BuildTools.exe'
        if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'Microsoft Corporation') { throw "assinatura do vs_BuildTools invalida: $($sig.Status)" }
        Log 'instalando Build Tools (demora; baixa uns 2-3 GB)...'
        $vsArgs = '--quiet --wait --norestart --nocache ' +
                '--add Microsoft.VisualStudio.Workload.VCTools ' +
                '--add Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ' +
                '--add Microsoft.VisualStudio.ComponentGroup.VC.Tools.142.x86.x64 ' +
                '--add Microsoft.VisualStudio.Component.Windows11SDK.26100'
        $p = Start-Process 'C:\Jenkins\download\vs_BuildTools.exe' -ArgumentList $vsArgs -Wait -PassThru
        Log "Build Tools saiu com $($p.ExitCode)"
        if ($p.ExitCode -notin 0, 3010) { throw "Build Tools saiu com $($p.ExitCode)" }
        if ($p.ExitCode -eq 3010) { Log 'Build Tools pede reinicio (3010) - nao reiniciei' }
    } else {
        Log 'Build Tools ja instalado'
    }
    $ts = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Microsoft\VC\v170\Platforms\x64\PlatformToolsets'
    Log "  toolsets: $((Get-ChildItem $ts -Directory -ErrorAction SilentlyContinue).Name -join ', ')"
    Log "  SDKs: $((Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\Include' -Directory -ErrorAction SilentlyContinue).Name -join ', ')"
    $c = New-Object System.IO.DriveInfo('C')
    Log ("  C: livre {0:N1} GB" -f ($c.AvailableFreeSpace / 1GB))
    Log 'FIM OK'
} catch {
    Log "ERRO: $_"
    Log 'FIM ERRO'
}
