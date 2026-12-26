# 使い捨ての GitHub の Windows でだけ動かす。入れる、試す、二重に入れない、再起動、失敗したら戻る、消す
param([string]$Build)
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'only on a GitHub-hosted runner' }
$setup = Join-Path $PSScriptRoot 'link-setup.ps1'
$bad = 0
function Check([bool]$ok, [string]$what) { if ($ok) { "ok    $what" } else { $script:bad++; "FAIL  $what" } }
$from = Join-Path $env:RUNNER_TEMP 'from'
New-Item -ItemType Directory $from | Out-Null
Copy-Item "$Build\lictor-link.exe", "$Build\*.dll" $from
# Lictor を使う、管理者でない利用者
$appPassword = ConvertTo-SecureString ('aA1!' + [guid]::NewGuid().ToString('N')) -AsPlainText -Force
New-LocalUser -Name 'lictor-t-app' -Password $appPassword | Out-Null
Add-LocalGroupMember -SID 'S-1-5-32-545' -Member 'lictor-t-app'
$app = New-Object Management.Automation.PSCredential("$env:COMPUTERNAME\lictor-t-app", $appPassword)
$tools = Join-Path $env:SystemDrive 'lictor-t'
New-Item -ItemType Directory $tools | Out-Null
Copy-Item "$Build\lictor_link_accounts_test.exe", "$Build\*.dll" $tools
icacls $tools /grant '*S-1-5-32-545:(OI)(CI)M' | Out-Null
function As-App([string[]]$words) {
    $out = Join-Path $tools ([guid]::NewGuid().ToString('N'))
    $p = Start-Process (Join-Path $tools 'lictor_link_accounts_test.exe') -ArgumentList $words -Credential $app -WorkingDirectory $tools -NoNewWindow -Wait -PassThru -RedirectStandardOutput $out
    (Get-Content $out -Raw)
}
$secret = 'throwaway-' + [guid]::NewGuid().ToString('N')
$arguments = @{ From = $from; Client = 'lictor-t-app'; Registry = 'registry'; RegistryUrl = 'wss://127.0.0.1:9'; AuthorityUrl = 'wss://127.0.0.1:9'
    AuthorityKey = ('a' * 64); ClientId = 'id'; ClientSecret = (ConvertTo-SecureString $secret -AsPlainText -Force) }

# 失敗したら戻る (常駐が始まらない設定)
$broken = $arguments.Clone(); $broken.Registry = ' '
$failed = $false
try { & $setup @broken 3>&1 | Out-String } catch { $failed = $true; "refused: $($_.Exception.Message)" }
Check $failed 'a setup that cannot start says so'
Check (-not (Get-LocalUser 'lictor-link' -ErrorAction SilentlyContinue) -and -not (Test-Path "$env:ProgramData\LictorLink") -and -not (Test-Path "$env:ProgramFiles\LictorLink") -and -not (Get-ScheduledTask LictorLink -ErrorAction SilentlyContinue)) 'and leaves nothing behind'

$said = & $setup @arguments 3>&1 | Out-String
$said
Check ($said -match 'BEGIN PUBLIC KEY' -and $said -notmatch 'PRIVATE' -and -not $said.Contains($secret)) 'it shows the public key and no secret'
Copy-Item "$env:ProgramData\LictorLink\key.pem" "$env:RUNNER_TEMP\k.pem"
$der = & "$env:ProgramFiles\Git\usr\bin\openssl.exe" pkey -in "$env:RUNNER_TEMP\k.pem" -pubout -outform DER -out "$env:RUNNER_TEMP\k.der"
Check ($said.Contains((Get-FileHash "$env:RUNNER_TEMP\k.der" -Algorithm SHA256).Hash.ToLower())) 'the fingerprint belongs to the key'
$link = Get-Process lictor-link
Check (@($link).Count -eq 1) 'one link runs'
$owner = (Get-CimInstance Win32_Process -Filter "ProcessId=$($link.Id)" | Invoke-CimMethod -MethodName GetOwner).User
Check ($owner -eq 'lictor-link') "it runs as its own account: $owner"
$linkSid = (Get-LocalUser 'lictor-link').SID.Value
$asked = As-App @('ask', 'lictor-link', $linkSid)
"ask: $asked"
Check ($asked -match 'not sent there is no credential') 'the user of Lictor reaches it (and it has no credential yet)'
$d = "$env:ProgramData\LictorLink"
$attacked = As-App @('attack', "$($link.Id)", 'lictor-link', "$d\key.pem", "$d\client-secret", "$d\settings.json")
$attacked
Check ($attacked -notmatch '=open' -and ([regex]::Matches($attacked, '=refused')).Count -eq 11) 'and gets at nothing of it'
$log = Get-Content "$d\log\link.log" -Raw
"log: $log"
Check (-not $log.Contains($secret) -and $log -notmatch 'PRIVATE') 'the log holds no secret'
$again = $false
try { & $setup @arguments | Out-Null } catch { $again = $true; "refused: $($_.Exception.Message)" }
Check ($again -and (Get-Process lictor-link)) 'a second setup changes nothing'
Stop-Process -Id $link.Id -Force
$back = $null
for ($i = 0; $i -lt 100 -and -not $back; $i++) { Start-Sleep 1; $back = Get-Process lictor-link -ErrorAction SilentlyContinue }
Check ($null -ne $back) "a killed link comes back by itself (after $i s)"
Check (@($back).Count -eq 1) 'and only one'
Start-Sleep 65
Check ($back -and (Get-Process lictor-link).Id -eq $back.Id) 'a running link is left alone'
Disable-ScheduledTask LictorLink | Out-Null; Stop-ScheduledTask LictorLink; Start-Sleep 70
Check ($null -eq (Get-Process lictor-link -ErrorAction SilentlyContinue)) 'disabling and stopping the task stops the link for good'
Enable-ScheduledTask LictorLink | Out-Null; Start-ScheduledTask LictorLink; Start-Sleep 3
Check ($null -ne (Get-Process lictor-link -ErrorAction SilentlyContinue)) 'starting it again starts the link'
& $setup -Remove | Out-String
Check (-not (Get-LocalUser 'lictor-link' -ErrorAction SilentlyContinue) -and -not (Test-Path $d) -and -not (Test-Path "$env:ProgramFiles\LictorLink") -and -not (Get-ScheduledTask LictorLink -ErrorAction SilentlyContinue) -and -not (Get-Process lictor-link -ErrorAction SilentlyContinue)) 'and -Remove takes it all away'
"$bad failures"
exit [int]($bad -gt 0)
