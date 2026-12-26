# lictor-link (Lictor の鍵を持つ常駐) を、この PC に入れる。管理者の PowerShell で 1 回だけ動かす。
#
#   入れる:   .\link-setup.ps1 -From <lictor-link.exe のフォルダ> -Client <Lictor を使う利用者> `
#               -Registry <登録先の code> -RegistryUrl wss://… -AuthorityUrl wss://… -AuthorityKey <指紋> -ClientId <id>
#   元に戻す: .\link-setup.ps1 -Remove
#
# することは 5 つ。途中で失敗したら、作った物を消して元に戻す。
#   1. 専用の利用者 lictor-link を作る (パスワードは乱数。タスク スケジューラに渡すだけで、表示も保存もしない)
#   2. 実行ファイルを Program Files に置く (管理者だけが書ける)
#   3. 鍵を作り、client secret を聞いて、専用の利用者と管理者だけが読めるフォルダに置く
#   4. 起動時に、専用の利用者で始めるタスクを作って、始める
#   5. Cernere に登録する公開鍵を出す
[CmdletBinding(DefaultParameterSetName = 'Install')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Install')][string]$From,
    [Parameter(Mandatory, ParameterSetName = 'Install')][string]$Client,
    [Parameter(Mandatory, ParameterSetName = 'Install')][string]$Registry,
    [Parameter(Mandatory, ParameterSetName = 'Install')][string]$RegistryUrl,
    [Parameter(Mandatory, ParameterSetName = 'Install')][string]$AuthorityUrl,
    [Parameter(Mandatory, ParameterSetName = 'Install')][string[]]$AuthorityKey,
    [Parameter(Mandatory, ParameterSetName = 'Install')][string]$ClientId,
    # 省くと画面で聞く。値をコマンドの行に書かないこと (履歴に残る)。
    [Parameter(ParameterSetName = 'Install')][securestring]$ClientSecret,
    [Parameter(ParameterSetName = 'Install')][string]$OpenSsl,
    [Parameter(Mandatory, ParameterSetName = 'Remove')][switch]$Remove
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$account = 'lictor-link'
$task = 'LictorLink'
$program = Join-Path $env:ProgramFiles 'LictorLink'
$data = Join-Path $env:ProgramData 'LictorLink'
$mark = 'Lictor link (link-setup.ps1)'

# タスクとして動くための権利 (バッチ ジョブとしてログオン) だけを、専用の利用者に足す・外す。
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.Principal;
public static class LictorLinkRights {
    [StructLayout(LayoutKind.Sequential)] struct Text { public ushort Length; public ushort MaximumLength; public IntPtr Buffer; }
    [StructLayout(LayoutKind.Sequential)] struct Attributes { public int Length; public IntPtr Root; public IntPtr Name; public int Flags; public IntPtr Descriptor; public IntPtr Quality; }
    [DllImport("advapi32.dll")] static extern int LsaOpenPolicy(IntPtr system, ref Attributes attributes, int access, out IntPtr policy);
    [DllImport("advapi32.dll")] static extern int LsaAddAccountRights(IntPtr policy, byte[] sid, Text[] rights, int count);
    [DllImport("advapi32.dll")] static extern int LsaRemoveAccountRights(IntPtr policy, byte[] sid, [MarshalAs(UnmanagedType.U1)] bool all, Text[] rights, int count);
    [DllImport("advapi32.dll")] static extern int LsaClose(IntPtr policy);
    [DllImport("advapi32.dll")] static extern int LsaNtStatusToWinError(int status);
    public static void Set(string account, bool grant) {
        const string right = "SeBatchLogonRight";
        const int lookupNames = 0x800, createAccount = 0x10;
        var sid = new SecurityIdentifier(account);
        var bytes = new byte[sid.BinaryLength];
        sid.GetBinaryForm(bytes, 0);
        var attributes = new Attributes { Length = Marshal.SizeOf(typeof(Attributes)) };
        IntPtr policy;
        Check(LsaOpenPolicy(IntPtr.Zero, ref attributes, lookupNames | createAccount, out policy));
        IntPtr buffer = Marshal.StringToHGlobalUni(right);
        try {
            var rights = new[] { new Text { Length = (ushort)(right.Length * 2), MaximumLength = (ushort)(right.Length * 2 + 2), Buffer = buffer } };
            Check(grant ? LsaAddAccountRights(policy, bytes, rights, 1) : LsaRemoveAccountRights(policy, bytes, false, rights, 1));
        } finally {
            Marshal.FreeHGlobal(buffer);
            LsaClose(policy);
        }
    }
    static void Check(int status) { if (status != 0) throw new Win32Exception(LsaNtStatusToWinError(status)); }
}
'@

function Test-Admin {
    $me = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
    $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}
function Remove-Link {
    $found = Get-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
    if ($found) {
        Disable-ScheduledTask -TaskName $task | Out-Null
        Stop-ScheduledTask -TaskName $task
        Unregister-ScheduledTask -TaskName $task -Confirm:$false
    }
    # タスクを止めても残った物。置いた場所の実行ファイルだけを止める。
    Get-Process -Name 'lictor-link' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (Join-Path $program 'lictor-link.exe') } | Stop-Process -Force
    $user = Get-LocalUser -Name $account -ErrorAction SilentlyContinue
    if ($user -and $user.Description -eq $mark) {
        # 権利が付く前に失敗していることもある。
        try { [LictorLinkRights]::Set($user.SID.Value, $false) } catch { Write-Verbose "$_" }
        Remove-LocalUser -Name $account
    }
    foreach ($folder in $program, $data) {
        for ($i = 0; (Test-Path $folder) -and $i -lt 20; $i++) {
            Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
            if (Test-Path $folder) { Start-Sleep -Milliseconds 250 }
        }
        if (Test-Path $folder) { Write-Warning "$folder が消えずに残っています" }
    }
}
# 管理者と SYSTEM のほかには、$rules の利用者だけに許すフォルダを作る。
function New-Guarded([string]$path, [hashtable]$rules) {
    New-Item -ItemType Directory -Path $path | Out-Null
    $list = New-Object Security.AccessControl.DirectorySecurity
    $list.SetAccessRuleProtection($true, $false)
    $list.SetOwner((New-Object Security.Principal.SecurityIdentifier 'S-1-5-32-544'))
    $all = @{ 'S-1-5-32-544' = 'FullControl'; 'S-1-5-18' = 'FullControl' } + $rules
    foreach ($sid in $all.Keys) {
        $list.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule((New-Object Security.Principal.SecurityIdentifier $sid), $all[$sid], 'ContainerInherit, ObjectInherit', 'None', 'Allow')))
    }
    Set-Acl -LiteralPath $path -AclObject $list
}
function Write-Text([string]$path, [string]$text) { [IO.File]::WriteAllText($path, $text, (New-Object Text.UTF8Encoding $false)) }
function Get-Sid([string]$name) { (New-Object Security.Principal.NTAccount $name).Translate([Security.Principal.SecurityIdentifier]).Value }

if (-not (Test-Admin)) { throw '管理者の PowerShell で動かしてください。' }
if ($Remove) {
    Remove-Link
    Write-Output '元に戻しました。Cernere に登録した鍵は、Cernere の側で失効させてください。'
    return
}

# ---- 何も変える前の確かめ ----
foreach ($name in 'lictor-link.exe') { if (-not (Test-Path (Join-Path $From $name))) { throw "$From に $name がありません。" } }
$clientSid = Get-Sid $Client
foreach ($url in $RegistryUrl, $AuthorityUrl) { if (-not $url.StartsWith('wss://')) { throw "$url は wss:// で始まっていません。" } }
foreach ($key in $AuthorityKey) { if ($key -cnotmatch '^[0-9a-f]{64}$') { throw 'AuthorityKey は、小文字の hex 64 桁です。' } }
if (Get-LocalUser -Name $account -ErrorAction SilentlyContinue) { throw "利用者 $account がもうあります。入れ直すときは、先に -Remove を動かしてください。" }
foreach ($folder in $program, $data) { if (Test-Path $folder) { throw "$folder がもうあります。入れ直すときは、先に -Remove を動かしてください。" } }
if (Get-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue) { throw "タスク $task がもうあります。入れ直すときは、先に -Remove を動かしてください。" }
if (-not $OpenSsl) {
    $OpenSsl = @("$env:ProgramFiles\Git\usr\bin\openssl.exe", "$env:ProgramFiles\Git\mingw64\bin\openssl.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $OpenSsl) { throw 'openssl.exe が見つかりません。Git for Windows に入っています。-OpenSsl で場所を渡してください。' }
if (-not $ClientSecret) { $ClientSecret = Read-Host 'Cernere が Lictor の登録で出した client secret' -AsSecureString }
$plain = [Net.NetworkCredential]::new('', $ClientSecret).Password.Trim()
if (-not $plain) { throw 'client secret が空です。' }

$done = $false
try {
    # ---- 1. 専用の利用者 ----
    $random = New-Object byte[] 32
    $source = [Security.Cryptography.RandomNumberGenerator]::Create()
    $source.GetBytes($random)
    $source.Dispose()
    $password = 'aA1!' + [Convert]::ToBase64String($random)
    New-LocalUser -Name $account -Description $mark -Password (ConvertTo-SecureString $password -AsPlainText -Force) `
        -PasswordNeverExpires -UserMayNotChangePassword -AccountNeverExpires | Out-Null
    $sid = (Get-LocalUser -Name $account).SID.Value
    [LictorLinkRights]::Set($sid, $true)

    # ---- 2. 実行ファイル ----
    New-Guarded $program @{ $sid = 'ReadAndExecute' }
    Copy-Item (Join-Path $From 'lictor-link.exe') $program
    Copy-Item (Join-Path $From '*.dll') $program

    # ---- 3. 鍵と設定 ----
    New-Guarded $data @{ $sid = 'ReadAndExecute' }
    New-Guarded (Join-Path $data 'log') @{ $sid = 'Modify'; $clientSid = 'ReadAndExecute' }
    $keyFile = Join-Path $data 'key.pem'
    $secretFile = Join-Path $data 'client-secret'
    & $OpenSsl genpkey -algorithm ed25519 -out $keyFile 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { throw '鍵を作れませんでした。' }
    $publicKey = (& $OpenSsl pkey -in $keyFile -pubout) -join "`n"
    if ($LASTEXITCODE -ne 0) { throw '公開鍵を取り出せませんでした。' }
    Write-Text $secretFile $plain
    $settings = [ordered]@{
        client = $clientSid; pipe = 'lictor-link'
        registry = [ordered]@{ service = $Registry; url = $RegistryUrl }
        authority = [ordered]@{ url = $AuthorityUrl; keys = @($AuthorityKey) }
        clientId = $ClientId; clientSecretFile = $secretFile; keyFile = $keyFile
    }
    $settingsFile = Join-Path $data 'settings.json'
    Write-Text $settingsFile ($settings | ConvertTo-Json -Depth 4)
    # openssl が付けた許可を捨てて、フォルダの許可だけにする。
    foreach ($file in $keyFile, $secretFile, $settingsFile) {
        $list = New-Object Security.AccessControl.FileSecurity
        $list.SetOwner((New-Object Security.Principal.SecurityIdentifier 'S-1-5-32-544'))
        $list.SetAccessRuleProtection($false, $false)
        Set-Acl -LiteralPath $file -AclObject $list
    }

    # ---- 4. タスク ----
    $log = Join-Path $data 'log\link.log'
    $line = '/d /s /c ""{0}" --config "{1}" >> "{2}" 2>&1"' -f (Join-Path $program 'lictor-link.exe'), $settingsFile, $log
    $action = New-ScheduledTaskAction -Execute (Join-Path $env:SystemRoot 'System32\cmd.exe') -Argument $line -WorkingDirectory $program
    $options = New-ScheduledTaskSettingsSet -ExecutionTimeLimit ([TimeSpan]::Zero) `
        -MultipleInstances IgnoreNew -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
    # 「失敗したら再起動」の設定は、始まった後に落ちたときには効かない。1 分ごとに始めようとし、動いていれば何もしない形にする。
    $triggers = @((New-ScheduledTaskTrigger -AtStartup), (New-ScheduledTaskTrigger -Once -At (Get-Date) -RepetitionInterval (New-TimeSpan -Minutes 1)))
    Register-ScheduledTask -TaskName $task -Description $mark -Action $action -Trigger $triggers -Settings $options `
        -User "$env:COMPUTERNAME\$account" -Password $password -RunLevel Limited | Out-Null
    Start-ScheduledTask -TaskName $task
    $ready = $null
    for ($i = 0; $i -lt 60 -and -not $ready; $i++) {
        Start-Sleep -Milliseconds 500
        if (Test-Path $log) { $ready = Select-String -LiteralPath $log -Pattern 'fingerprint is ([0-9a-f]{64})' | Select-Object -First 1 }
    }
    if (-not $ready) {
        $said = if (Test-Path $log) { Get-Content -LiteralPath $log -Raw } else { "記録がありません。タスクの結果: $((Get-ScheduledTaskInfo -TaskName $task).LastTaskResult)" }
        throw "常駐が始まりませんでした。$said"
    }

    # ---- 5. 公開鍵 ----
    Write-Output '常駐が動いています。次の公開鍵を、Cernere に Lictor の鍵として登録してください (秘密ではありません)。'
    Write-Output $publicKey
    Write-Output "指紋: $($ready.Matches[0].Groups[1].Value)"
    Write-Output "記録: $log"
    $done = $true
} finally {
    $plain = $null
    $password = $null
    if (-not $done) {
        Write-Warning '途中で失敗したので、作った物を消します。'
        Remove-Link
    }
}
