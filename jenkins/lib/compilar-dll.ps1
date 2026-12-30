<#
Compila o kailleraclient.dll de uma branch/tag do kaillera-client numa pasta fixa.

  compilar-dll.ps1 -Pasta C:\w\_kc -Ref master -Copiar saida\dll            x64 + x86, igual ao CI (v142)
  compilar-dll.ps1 -Pasta C:\w\_kc-broadcaster -Ref feature/wecamp-broadcaster -Broadcaster -Copiar saida\dll
      so x64, pelo build.bat do proprio branch (define WECAMP_BROADCASTER); confere o marcador
#>
param(
    [Parameter(Mandatory)][string]$Pasta,
    [Parameter(Mandatory)][string]$Ref,
    [Parameter(Mandatory)][string]$Copiar,
    [switch]$Broadcaster,
    [switch]$SemEsperar,   # nao espera acabar a transmissao (job broadcaster)
    [string]$Repo = 'https://github.com/TIERES/kaillera-client.git'
)
. "$PSScriptRoot\Comum.ps1"
if ($Ref -notmatch '^[A-Za-z0-9._/-]+$') { throw "ref invalida: $Ref" }
$Copiar = [IO.Path]::GetFullPath((Join-Path (Get-Location).Path $Copiar))   # antes do Push-Location

if (-not $SemEsperar) { Wait-SemTransmissao }
Write-Etapa "kailleraclient.dll $Ref em $Pasta"
New-Item -ItemType Directory -Force -Path $Pasta | Out-Null
Push-Location $Pasta
try {
    if (-not (Test-Path .git)) {
        Invoke-Nativo { git init -q . } | Out-Null
        Invoke-Nativo { git remote add origin $Repo } | Out-Null
    }
    # historico inteiro + tags: o GIT_REVISION vem do git describe
    Invoke-Nativo { git fetch --tags --force origin $Ref } | Select-Object -Last 3 | ForEach-Object { Write-Host "  $_" }
    if ($LASTEXITCODE -ne 0) { throw "git fetch de $Ref falhou" }
    Invoke-Nativo { git checkout -q -f --detach FETCH_HEAD } | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "git checkout de $Ref falhou" }
    $rev = ((Invoke-Nativo { git describe --tags --always }) -join '').Trim()
    Write-Host "  commit $((Invoke-Nativo { git log -1 --format='%h %s' }) -join '')  (GIT_REVISION=$rev)"

    New-Item -ItemType Directory -Force -Path $Copiar | Out-Null
    if ($Broadcaster) {
        # build.bat do branch: acha o MSBuild pelo vswhere e passa "WECAMP_BROADCASTER;GIT_REVISION=..."
        $saida = Invoke-Nativo { cmd.exe /d /c 'build.bat < NUL' }
        $saida | Where-Object { $_ -match 'error|warning C|->|Version|Found MSBuild|Toolset' } | Select-Object -Last 15 | ForEach-Object { Write-Host "  $_" }
        $dll = Join-Path $Pasta 'x64\Release\kailleraclient.dll'
        # sem mudanca no codigo o MSBuild nao regrava a DLL: vale a versao gravada nela (= o commit)
        if (-not (Test-Path $dll)) { throw 'o build.bat nao gerou x64\Release\kailleraclient.dll' }
        $v = Get-VersaoDll $dll
        if ($v -ne $rev) { throw "a DLL diz '$v', mas o commit compilado e $rev (o build.bat falhou?)" }
        if (-not (Test-Marcador $dll 'WECAMP_BROADCASTER')) { throw 'a DLL nao tem WECAMP_BROADCASTER (branch errado?)' }
        Copy-Item $dll (Join-Path $Copiar 'kailleraclient-x64.dll') -Force
    } else {
        $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
        $msb = @(& $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe')[0]
        foreach ($plat in 'x64', 'Win32') {
            $saida = Invoke-Nativo { & $msb n02p.vcxproj /nologo /v:minimal /p:Configuration=Release /p:Platform=$plat /p:PlatformToolset=v142 /p:WindowsTargetPlatformVersion=10.0 "/p:ExtraDefines=GIT_REVISION=$rev" }
            if ($LASTEXITCODE -ne 0) { $saida | Select-Object -Last 30 | ForEach-Object { Write-Host "  $_" }; throw "msbuild $plat saiu com $LASTEXITCODE" }
        }
        Copy-Item 'x64\Release\kailleraclient.dll' (Join-Path $Copiar 'kailleraclient-x64.dll') -Force
        Copy-Item 'Release\kailleraclient.dll' (Join-Path $Copiar 'kailleraclient-x86.dll') -Force
    }
} finally { Pop-Location }
Get-ChildItem $Copiar -Filter 'kailleraclient-*.dll' | ForEach-Object {
    Write-Host ("  {0}: {1} bytes, md5 {2}, '{3}'" -f $_.Name, $_.Length, (Get-Md5 $_.FullName), (Get-VersaoDll $_.FullName))
}
