<#
Baixa as DLLs oficiais (x64 e x86) do GitHub Release de uma tag do kaillera-client - as que o CI
compilou - e confere se as duas dizem "N02 <tag>".

  baixar-dll-release.ps1 -Tag v.TIERES.0.41 -Saida saida\dll
#>
param([Parameter(Mandatory)][string]$Tag, [Parameter(Mandatory)][string]$Saida)
. "$PSScriptRoot\Comum.ps1"
if ($Tag -notmatch '^v[A-Za-z0-9.+_-]+$') { throw "tag invalida: $Tag" }

Write-Etapa "DLLs do GitHub Release $Tag"
$rel = Invoke-GitHub "repos/TIERES/kaillera-client/releases/tags/$Tag"
if (Test-Path $Saida) { Remove-Item -Recurse -Force $Saida }
New-Item -ItemType Directory -Force -Path $Saida | Out-Null
$tmp = Join-Path $Saida '_zip'
foreach ($arch in 'x64', 'x86') {
    $asset = $rel.assets | Where-Object { $_.name -like "kailleraclient-$arch-*.zip" } | Select-Object -First 1
    if (-not $asset) { throw "o Release $Tag nao tem kailleraclient-$arch-*.zip (o CI terminou?)" }
    $zip = Join-Path $tmp $asset.name
    Save-Url $asset.browser_download_url $zip
    $dir = Join-Path $tmp $arch
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $dir)
    $dll = Join-Path $Saida "kailleraclient-$arch.dll"
    Copy-Item (Join-Path $dir 'kailleraclient.dll') $dll
    $v = Get-VersaoDll $dll
    Write-Host ("  {0}: {1} bytes, md5 {2}, '{3}'" -f (Split-Path $dll -Leaf), (Get-Item $dll).Length, (Get-Md5 $dll), $v)
    if ($v -ne $Tag) { throw "a DLL $arch do Release diz '$v', nao $Tag" }
}
Remove-Item -Recurse -Force $tmp
