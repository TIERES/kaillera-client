# WE Camp broadcaster - da ao usuario local "tieres" privilegios de administrador.
#
# Para que serve: com o tieres no grupo Administradores, a sessao SSH (porta 2021) entra
# elevada e consegue cuidar da maquina sem ninguem na frente dela: listar e parar o agente
# (que roda como SYSTEM), reiniciar a tarefa agendada, ver servicos e processos.
#
# Como usar: clique com o botao direito em C:\broadcaster\dar-admin-tieres.cmd e escolha
# "Executar como administrador" (ou so de dois cliques: ele pede a elevacao sozinho).
# Pode rodar mais de uma vez: se o tieres ja for administrador, nada muda.
#
# O que faz:
#   1. coloca o tieres no grupo Administradores (pelo SID S-1-5-32-544, que vale em
#      qualquer idioma do Windows - "Administradores" / "Administrators");
#   2. mostra o grupo e o servico SSH, para conferir;
#   3. grava tudo em C:\broadcaster\logs\dar-admin-tieres.log.
# Nao mexe na configuracao do SSH, no firewall nem em senhas. Vale a partir da proxima
# conexao SSH (cada conexao e um login novo); nao precisa reiniciar a maquina.
#
# Para desfazer (como administrador):
#   Remove-LocalGroupMember -SID S-1-5-32-544 -Member tieres
param([string]$User = 'tieres')

$ErrorActionPreference = 'Stop'

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Este script precisa de administrador: abrindo de novo com elevacao...'
    Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -Verb RunAs `
        -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-User', $User)
    exit
}

$logDir = Join-Path $PSScriptRoot 'logs'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
Start-Transcript -Path (Join-Path $logDir 'dar-admin-tieres.log') -Append | Out-Null
try {
    Write-Host "== $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') - $env:COMPUTERNAME"

    $account = Get-LocalUser -Name $User -ErrorAction SilentlyContinue
    if (-not $account) { throw "O usuario local '$User' nao existe nesta maquina." }
    $group = Get-LocalGroup -SID 'S-1-5-32-544'
    Write-Host "Usuario: $($account.Name) (SID $($account.SID)); grupo: $($group.Name)"

    try {
        Add-LocalGroupMember -Group $group -Member $account
        Write-Host "OK: '$User' agora esta no grupo $($group.Name)."
    } catch [Microsoft.PowerShell.Commands.MemberExistsException] {
        Write-Host "'$User' ja estava no grupo $($group.Name) - nada mudou."
    }

    # Conferencia. "net localgroup" em vez de Get-LocalGroupMember: este falha quando o
    # grupo tem uma conta apagada (SID orfao), o que e comum em maquinas antigas.
    Write-Host ''
    Write-Host "Membros do grupo $($group.Name):"
    & net.exe localgroup "$($group.Name)" | Where-Object { $_ -and $_ -notmatch '^-+$' } | ForEach-Object { Write-Host "  $_" }

    Write-Host ''
    $sshd = Get-Service -Name sshd -ErrorAction SilentlyContinue
    if ($sshd) {
        Write-Host "Servico SSH: $($sshd.DisplayName) - $($sshd.Status), inicio $($sshd.StartType)"
        $config = Join-Path $env:ProgramData 'ssh\sshd_config'
        if (Test-Path -LiteralPath $config) {
            Select-String -LiteralPath $config -Pattern '^\s*(Port|PasswordAuthentication|Match|AuthorizedKeysFile)\b' |
                ForEach-Object { Write-Host "  sshd_config: $($_.Line.Trim())" }
        }
    } else {
        Write-Host 'Servico "sshd" (OpenSSH do Windows) nao encontrado: o SSH desta maquina e outro programa.'
    }

    Write-Host ''
    Write-Host 'Pronto. A proxima conexao SSH do tieres ja entra como administrador.'
} catch {
    Write-Host ''
    Write-Host "ERRO: $($_.Exception.Message)" -ForegroundColor Red
} finally {
    Stop-Transcript | Out-Null
}
Write-Host ''
Read-Host 'Tecle Enter para fechar'
