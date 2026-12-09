<#
Installs EchoTablet (a nEVR plugin) for the current Windows user, into every nEVR it finds:

  %LOCALAPPDATA%\nevr\echovr                      nEVR started directly
  %LOCALAPPDATA%\EchoVR_Launcher\nevr\<version>\  each Echo VR launcher version

In each one:
  plugins\             EchoTablet.dll (+ EchoTablet.ini: kept if you already have it, so your volumes stay)
  config.yaml          x-local-plugins: true and an EchoTablet entry (early: true: its package mounts before the
                       game reads its data)
  launcher-mods.json   (launcher versions only) EchoTablet as a mod added from disk, on, with its checksum

config.yaml is merged: other sections and other plugins stay; our entry is replaced. Backups are kept.

Usage (PowerShell), with the pack zip next to this script:
  powershell -ExecutionPolicy Bypass -File install_nevr_local.ps1
  ... -Pack EchoTablet-nevr-1.0.0.zip -Root <nevr root> -LauncherRoot <launcher nevr folder>
  ... -Uninstall      (removes EchoTablet and its entries again)
#>
param(
    [string]$Pack = "",
    [string]$Root = (Join-Path $env:LOCALAPPDATA "nevr\echovr"),
    [string]$LauncherRoot = (Join-Path $env:LOCALAPPDATA "EchoVR_Launcher\nevr"),
    [switch]$Uninstall,
    [switch]$IgnoreRunning          # tests only
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Dll = "EchoTablet.dll"
$Ini = "EchoTablet.ini"
$Name = "EchoTablet"
$Utf8 = New-Object Text.UTF8Encoding $false
$stamp = Get-Date -Format yyyyMMdd-HHmmss

function Fail($m) { Write-Host "ERROR: $m" -ForegroundColor Red; exit 1 }

# --- where to install ---
$targets = New-Object System.Collections.Generic.List[object]
if (Test-Path (Join-Path $Root "nevr-runtime.dll")) { $targets.Add([pscustomobject]@{ Dir = $Root; Launcher = $false }) }
if (Test-Path $LauncherRoot) {
    Get-ChildItem $LauncherRoot -Directory | Where-Object {
        (Test-Path (Join-Path $_.FullName "config.yaml")) -or (Test-Path (Join-Path $_.FullName "launcher-mods.json")) -or
        (Test-Path (Join-Path $_.FullName "nevr-runtime.dll"))
    } | ForEach-Object { $targets.Add([pscustomobject]@{ Dir = $_.FullName; Launcher = $true }) }
}
if ($targets.Count -eq 0) {
    Fail "no nEVR found (looked in $Root and $LauncherRoot\*). Start the game once with nEVR or the launcher, or pass -Root."
}
if (-not $IgnoreRunning -and (Get-Process echovr, echovr_openxr -ErrorAction SilentlyContinue)) { Fail "Echo VR is running: close it first." }

# --- the pack ---
$tmp = $null; $sha = ""; $ver = ""
if (-not $Uninstall) {
    if (-not $Pack) {
        $Pack = Get-ChildItem $here -Filter "EchoTablet-nevr-*.zip" | Sort-Object LastWriteTime -Descending |
            Select-Object -First 1 -ExpandProperty FullName
    }
    if (-not $Pack -or -not (Test-Path $Pack)) { Fail "no EchoTablet pack zip (put EchoTablet-nevr-<version>.zip next to this script, or pass -Pack)." }
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("echotablet-" + [guid]::NewGuid())
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path $Pack), $tmp)
    if (-not (Test-Path (Join-Path $tmp "plugins\$Dll"))) { Fail "$Pack has no plugins\${Dll}: not an EchoTablet nEVR pack." }
    $sha = (Get-FileHash -Algorithm SHA256 (Join-Path $tmp "plugins\$Dll")).Hash.ToLower()
    $ver = (Select-String -Path (Join-Path $tmp "README.txt") -Pattern '^EchoTablet (\S+)' -ErrorAction SilentlyContinue |
        Select-Object -First 1).Matches.Groups[1].Value
}

function EntryFile($e) {
    $n = $null; $file = $null
    foreach ($l in $e) {
        if ($l -match '^\s*-?\s*name\s*:\s*"?([^"#]+?)"?\s*$') { $n = $Matches[1] }
        if ($l -match '^\s*-?\s*file\s*:\s*"?([^"#]+?)"?\s*$') { $file = $Matches[1] }
    }
    if ($file) { return $file } elseif ($n) { return "$n.dll" } else { return "" }
}

# config.yaml: keeps everything except our entry and the local-plugins line.
function Merge-Config($config, $early) {
    $lines = @()
    if (Test-Path $config) {
        Copy-Item $config "$config.bak-$stamp"
        $lines = Get-Content $config
    }
    $head = New-Object System.Collections.Generic.List[string]
    $keep = New-Object System.Collections.Generic.List[string]
    $entries = New-Object System.Collections.Generic.List[object]
    $inPlugins = $false; $cur = $null; $seenKey = $false
    foreach ($l in $lines) {
        if ($l -match '^\s*x-local-plugins\s*:') { $seenKey = $true; continue }
        if (-not $seenKey -and ($l -match '^\s*#' -or $l.Trim() -eq "")) { $head.Add($l); continue }
        $seenKey = $true
        if ($l -match '^plugins\s*:') { $inPlugins = $true; continue }
        if ($inPlugins -and $l -match '^\S') { $inPlugins = $false }
        if (-not $inPlugins) { $keep.Add($l); continue }
        if ($l -match '^\s*-\s') { $cur = New-Object System.Collections.Generic.List[string]; $entries.Add($cur) }
        if ($null -ne $cur) { $cur.Add($l) }
    }
    $others = @($entries | Where-Object { (EntryFile $_) -ne $Dll })
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($l in $head) { $out.Add($l) }
    $out.Add("x-local-plugins: true")
    foreach ($l in $keep) { $out.Add($l) }
    while ($out.Count -gt 1 -and $out[$out.Count - 1].Trim() -eq "") { $out.RemoveAt($out.Count - 1) }
    $out.Add("plugins:")
    foreach ($e in $others) { foreach ($l in $e) { $out.Add($l) } }
    if (-not $Uninstall) {
        $out.Add("  - name: `"$Name`"")
        $out.Add("    file: `"$Dll`"")
        $out.Add("    enabled: true")
        if ($early) { $out.Add("    early: true") }
    }
    [IO.File]::WriteAllLines($config, $out, $Utf8)
}

# launcher-mods.json: EchoTablet as a mod added from disk (what the Mods page's add-from-disk writes).
function Merge-LauncherMods($dir) {
    $path = Join-Path $dir "launcher-mods.json"
    $o = $null
    if (Test-Path $path) {
        Copy-Item $path "$path.bak-$stamp"
        try { $o = Get-Content -Raw $path | ConvertFrom-Json } catch { $o = $null }
    }
    if ($null -eq $o -or $o -isnot [pscustomobject]) { $o = [pscustomobject]@{} }
    $add = @()
    if ($o.PSObject.Properties["add"]) { $add = @($o.add | Where-Object { $_ -and $_.file -ne $null -and $_.file -ine $Dll }) }
    if (-not $Uninstall) {
        $add += [pscustomobject]@{ enabled = $true; file = $Dll; launcher = [pscustomobject]@{ local = $true }; name = $Name; sha256 = $sha }
    }
    if ($o.PSObject.Properties["add"]) { $o.add = $add } else { $o | Add-Member -NotePropertyName add -NotePropertyValue $add }
    # an earlier override turning EchoTablet off goes
    if ($o.PSObject.Properties["overrides"] -and $o.overrides.PSObject.Properties[$Dll]) { $o.overrides.PSObject.Properties.Remove($Dll) }
    if (-not $o.PSObject.Properties["version"]) { $o | Add-Member -NotePropertyName version -NotePropertyValue 1 }
    [IO.File]::WriteAllText($path, ($o | ConvertTo-Json -Depth 32), $Utf8)
}

try {
    foreach ($t in $targets) {
        $kind = if ($t.Launcher) { "launcher version $(Split-Path -Leaf $t.Dir)" } else { "nEVR" }
        $plugins = Join-Path $t.Dir "plugins"
        if ($Uninstall) {
            Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $plugins $Dll)
        } else {
            New-Item -ItemType Directory -Force $plugins | Out-Null
            Copy-Item -Force (Join-Path $tmp "plugins\$Dll") $plugins
            $iniDest = Join-Path $plugins $Ini
            if (-not (Test-Path $iniDest)) { Copy-Item (Join-Path $tmp "plugins\$Ini") $iniDest }   # keep existing volumes
        }
        Merge-Config (Join-Path $t.Dir "config.yaml") (-not $t.Launcher)   # early only outside the launcher
        if ($t.Launcher) { Merge-LauncherMods $t.Dir }
        if ($Uninstall) {
            Write-Host "EchoTablet removed from $kind ($($t.Dir)); EchoTablet.ini kept, local plugins stay on." -ForegroundColor Green
        } else {
            Write-Host "EchoTablet $ver installed in $kind ($($t.Dir))" -ForegroundColor Green
            Write-Host "  plugins\EchoTablet.dll (+ .ini), config.yaml: local plugins on, EchoTablet listed (early)"
            if ($t.Launcher) { Write-Host "  launcher-mods.json: EchoTablet added as a mod from disk (on)" }
            Write-Host "  log: $(Join-Path $t.Dir '_local\echoCombatBetaLogs\EchoTablet.log')"
        }
    }
} finally { if ($tmp) { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue } }
if (-not $Uninstall) { Write-Host "Start Echo VR (directly with nEVR, or from the launcher: EchoTablet is on its Mods page)." }
