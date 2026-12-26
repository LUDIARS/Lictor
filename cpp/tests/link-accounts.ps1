# lictor-link と、別の利用者のプログラムを使う試験 (link_accounts_test.cpp)。
# 試験用の利用者を 3 つ作り、終わりに消す。使い捨ての PC でだけ動かすため、GitHub Actions の外では何もしない。
#   pwsh cpp/tests/link-accounts.ps1 <実行ファイルのあるフォルダ>
param([Parameter(Mandatory)][string]$Build)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'link-accounts.ps1 makes accounts: it runs only on a GitHub-hosted runner' }

$work = Join-Path $env:SystemDrive ('lictor-link-test-' + [guid]::NewGuid().ToString('N'))
$users = @{ LICTOR_TEST_LINK_USER = 'lictor-t-link'; LICTOR_TEST_APP_USER = 'lictor-t-app'; LICTOR_TEST_OTHER_USER = 'lictor-t-other' }
$bytes = [byte[]]::new(24)
[System.Security.Cryptography.RandomNumberGenerator]::Fill($bytes)
$password = 'aA1!' + [Convert]::ToBase64String($bytes)
Write-Output "::add-mask::$password"
$code = 1
try {
    foreach ($entry in $users.GetEnumerator()) {
        New-LocalUser -Name $entry.Value -Password (ConvertTo-SecureString $password -AsPlainText -Force) -AccountNeverExpires | Out-Null
        Add-LocalGroupMember -SID 'S-1-5-32-545' -Member $entry.Value
        Set-Item "env:$($entry.Key)" $entry.Value
    }
    $env:LICTOR_TEST_PASSWORD = $password
    New-Item -ItemType Directory "$work\bin", "$work\data" | Out-Null
    Copy-Item "$Build\lictor-link.exe", "$Build\lictor_link_accounts_test.exe", "$Build\*.dll" "$work\bin"
    icacls $work /grant '*S-1-5-32-545:(OI)(CI)RX' | Out-Null
    & "$work\bin\lictor_link_accounts_test.exe" "$work\bin\lictor-link.exe" "$work\bin\lictor_link_accounts_test.exe" "$work\data"
    $code = $LASTEXITCODE
} finally {
    Remove-Item Env:\LICTOR_TEST_PASSWORD -ErrorAction SilentlyContinue
    foreach ($name in $users.Values) { Remove-LocalUser -Name $name -ErrorAction SilentlyContinue }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
exit $code
