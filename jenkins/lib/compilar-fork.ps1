<#
Compila o retroarch.exe do fork (TIERES/retroarch-k3-ffw) numa pasta fixa, para os builds seguintes
aproveitarem o que ja foi compilado (o primeiro leva ~25 min no notebook).

  compilar-fork.ps1 -Pasta C:\w\_fork -Ref v1.16.0.K.FFW.TIERES.0.19 -Copiar saida\exe [-Limpo] [-Marcador WECAMP_STREAM_URL]

Usa o MSYS2 copiado do PC do Walter (mesmo gcc/SDL2 das versoes publicadas). config.mk/config.h
ficam fora do git: roda ./configure (sem opcoes) quando faltam ou estao velhos.
#>
param(
    [Parameter(Mandatory)][string]$Pasta,
    [Parameter(Mandatory)][string]$Ref,
    [string]$Copiar,
    [switch]$Limpo,
    [string]$Marcador,
    [switch]$SemEsperar,   # nao espera acabar a transmissao (job broadcaster)
    [string]$Repo = 'https://github.com/TIERES/retroarch-k3-ffw.git'
)
. "$PSScriptRoot\Comum.ps1"
if ($Ref -notmatch '^[A-Za-z0-9._/-]+$') { throw "ref invalida: $Ref" }

if (-not $SemEsperar) { Wait-SemTransmissao }
Write-Etapa "fork $Ref em $Pasta"
New-Item -ItemType Directory -Force -Path $Pasta | Out-Null
Push-Location $Pasta
try {
    if (-not (Test-Path .git)) {
        Invoke-Nativo { git init -q . } | Out-Null
        Invoke-Nativo { git remote add origin $Repo } | Out-Null
    }
    Invoke-Nativo { git fetch --depth 1 --force origin $Ref } | ForEach-Object { Write-Host "  $_" }
    if ($LASTEXITCODE -ne 0) { throw "git fetch de $Ref falhou" }
    Invoke-Nativo { git checkout -q -f --detach FETCH_HEAD } | ForEach-Object { Write-Host "  $_" }
    if ($LASTEXITCODE -ne 0) { throw "git checkout de $Ref falhou" }
    $commit = (Invoke-Nativo { git log -1 --format='%h %s' }) -join ''
    Write-Host "  commit: $commit"
    if ($Limpo -and (Test-Path out)) { Remove-Item -Recurse -Force out, obj-unix -ErrorAction SilentlyContinue }
} finally { Pop-Location }

Invoke-Msys $Pasta @'
set -e
# o Makefile.common grava o commit no exe ("Git: xxxxxxx", version_git.c) com "git rev-parse";
# o MSYS nao enxerga o Git do Windows e, sem ele, o make usaria um git-version.cache velho ou nada
export PATH="$PATH:/c/Program Files/Git/cmd"
gcc --version | head -1
echo "commit no exe: $(git rev-parse --short HEAD)"
if [ ! -f config.mk ] || [ -n "$(find configure qb -newer config.mk -print -quit)" ]; then
  echo "== ./configure =="
  ./configure > .jenkins-configure.log 2>&1 || { tail -40 .jenkins-configure.log; exit 1; }
  echo "configure ok"
fi
set +e
make OUTDIR=out -j4 2>&1 | tee .jenkins-make.log
st=${PIPESTATUS[0]}
# dependencias (.d) apontando para arquivo que nao existe mais (pasta movida, arquivo apagado no git):
# recompila do zero uma vez
if [ $st -ne 0 ] && grep -qE "No rule to make target|Sem regra para processar o alvo" .jenkins-make.log; then
  echo "== dependencias velhas: recompilando do zero =="
  rm -rf out/obj-unix
  make OUTDIR=out -j4
  st=$?
fi
rm -f .jenkins-make.log
exit $st
'@

$exe = Join-Path $Pasta 'out\retroarch.exe'
if (-not (Test-Path $exe)) { throw "o build nao gerou $exe" }
$versao = Get-VersaoExe $exe
Write-Host ("  retroarch.exe {0} bytes, md5 {1}, versao {2}" -f (Get-Item $exe).Length, (Get-Md5 $exe), $versao)
if ($Marcador -and -not (Test-Marcador $exe $Marcador)) { throw "o exe nao tem '$Marcador' (branch errado?)" }
# tag de versao (v1.16.0.K.FFW.TIERES.0.19): o exe tem que dizer a mesma versao
if ($Ref -match '^v([0-9]+\.[0-9]+\.[0-9]+\.K\.FFW\.TIERES\.[0-9.]+)$' -and $versao -ne $Matches[1]) {
    throw "o exe diz '$versao', mas a tag e $Ref (o version.all foi atualizado no commit da tag?)"
}
if ($Copiar) {
    New-Item -ItemType Directory -Force -Path $Copiar | Out-Null
    Copy-Item $exe (Join-Path $Copiar 'retroarch.exe') -Force
    Save-Texto (Join-Path $Copiar 'retroarch.txt') "versao`t$versao`ncommit`t$commit`nref`t$Ref`nmd5`t$(Get-Md5 $exe)`n"
}
