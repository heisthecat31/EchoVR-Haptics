<#
Installs EchoTablet, or with -Plugin EchoVR-Haptics the haptics-only build (haptics, FOV, desktop eye and their
settings page, no tablet), for the current Windows user, into every nEVR it finds. The two are one or the other:
installing one turns the other off. Personal Disc (below) comes with EchoTablet only.

  %LOCALAPPDATA%\nevr\echovr                      nEVR started directly
  %LOCALAPPDATA%\EchoVR_Launcher\nevr\<version>\  each Echo VR launcher version

In each one:
  plugins\             EchoTablet.dll (+ EchoTablet.ini: kept if you already have it, so your levels stay)
  config.yaml          x-local-plugins: true (local plugins on; the launcher keeps this line) and an EchoTablet
                       entry (early)
  launcher-mods.json   (launcher versions only) EchoTablet as a mod added from disk, on, with its checksum, the
                       same as the launcher's Mods page "add from disk": the launcher lists it at every start

config.yaml is merged: other sections and other plugins stay; our entry is replaced. Backups are kept.
An EchoVR-Haptics entry is taken out (turned off in the launcher): it is built into EchoTablet.dll. With
-Plugin EchoVR-Haptics it is the other way round: EchoVR-Haptics.dll goes in and an EchoTablet entry is taken out.

Personal Disc v3.0.1 (the tablet's personal disc / goalie need it): its two scripts go into each game copy nEVR
runs (bin\win10\scripts, found from nevr-install.txt, structure.json and nevr-root.json). The game's own scripts
are kept beside them as <name>.echotablet-original; -Uninstall puts them back.

Usage (PowerShell), with the pack zip next to this script:
  powershell -ExecutionPolicy Bypass -File install_nevr_local.ps1
  ... -Pack EchoTablet-nevr-<version>.zip -Root <nevr root> -LauncherRoot <launcher nevr folder>
  ... -Uninstall      (removes EchoTablet and its entries again)
#>
param(
    [ValidateSet("EchoTablet", "EchoVR-Haptics")]
    [string]$Plugin = "EchoTablet",
    [string]$Pack = "",
    [string]$Root = (Join-Path $env:LOCALAPPDATA "nevr\echovr"),
    [string]$LauncherRoot = (Join-Path $env:LOCALAPPDATA "EchoVR_Launcher\nevr"),
    [switch]$Uninstall,
    [string[]]$GameBin = @(),       # extra game bin\win10 folders (tests, or a nEVR the installer can't find)
    [switch]$IgnoreRunning          # tests only
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Name = $Plugin
$Dll = "$Plugin.dll"
$Tablet = $Plugin -eq "EchoTablet"
$Ini = if ($Tablet) { "EchoTablet.ini" } else { "" }
# One or the other (both hook the same haptics / FOV / settings code): the other one's entries go.
$Superseded = if ($Tablet) { @("EchoVR-Haptics.dll") } else { @("EchoTablet.dll") }
$Other = if ($Tablet) { "EchoVR-Haptics" } else { "EchoTablet" }
$Ours = @($Dll) + $Superseded
$Utf8 = New-Object Text.UTF8Encoding $false
$stamp = Get-Date -Format yyyyMMdd-HHmmss
$Sha = ""
$ver = ""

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
$tmp = $null
if (-not $Uninstall) {
    if (-not $Pack) {
        $Pack = Get-ChildItem $here -Filter "$Name-nevr-*.zip" | Sort-Object LastWriteTime -Descending |
            Select-Object -First 1 -ExpandProperty FullName
    }
    if (-not $Pack -or -not (Test-Path $Pack)) { Fail "no $Name pack zip (put $Name-nevr-<version>.zip next to this script, or pass -Pack)." }
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("echotablet-" + [guid]::NewGuid())
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path $Pack), $tmp)
    if (-not (Test-Path (Join-Path $tmp "plugins\$Dll"))) { Fail "$Pack has no plugins\${Dll}: not a $Name nEVR pack." }
    $Sha = (Get-FileHash -Algorithm SHA256 (Join-Path $tmp "plugins\$Dll")).Hash.ToLower()
    if ($Tablet) {
        foreach ($n in "351c49438bd38225.dll", "38965d90a823f03f.dll") {
            if (-not (Test-Path (Join-Path $tmp "personaldisc\$n"))) { Fail "$Pack has no personaldisc\${n}: use the full EchoTablet nEVR pack." }
        }
    }
    $m = Select-String -Path (Join-Path $tmp "README.txt") -Pattern ('^' + [regex]::Escape($Name) + ' (\S+)') -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($m) { $ver = $m.Matches[0].Groups[1].Value }
}

function EntryFile($e) {
    $name = $null; $file = $null
    foreach ($l in $e) {
        if ($l -match '^\s*-?\s*name\s*:\s*"?([^"#]+?)"?\s*$') { $name = $Matches[1] }
        if ($l -match '^\s*-?\s*file\s*:\s*"?([^"#]+?)"?\s*$') { $file = $Matches[1] }
    }
    if ($file) { return $file } elseif ($name) { return "$name.dll" } else { return "" }
}

# config.yaml: keeps everything except our entries and the local-plugins line; returns whether EchoVR-Haptics went.
function Merge-Config($config, $early) {
    $lines = @()
    if (Test-Path $config) {
        Copy-Item $config "$config.bak-$stamp"
        $lines = Get-Content $config
    }
    $head = New-Object System.Collections.Generic.List[string]   # comment lines before the first key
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
    $others = @($entries | Where-Object { $Ours -notcontains (EntryFile $_) })
    $dropped = @($entries | Where-Object { $Superseded -contains (EntryFile $_) })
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
    return ($dropped.Count -gt 0)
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
    $oldAdded = $false
    foreach ($a in $add) { if ($Superseded -icontains $a.file) { $a.enabled = $false; $oldAdded = $true } }
    if (-not $Uninstall) {
        $add += [pscustomobject]@{
            enabled  = $true
            file     = $Dll
            launcher = [pscustomobject]@{ local = $true }
            name     = $Name
            sha256   = $Sha
        }
    }
    if ($o.PSObject.Properties["add"]) { $o.add = $add } else { $o | Add-Member -NotePropertyName add -NotePropertyValue $add }
    # an EchoVR-Haptics.dll put there by hand: turned off by an override
    foreach ($s in $Superseded) {
        if (-not $oldAdded -and (Test-Path (Join-Path $dir "plugins\$s"))) {
            if (-not $o.PSObject.Properties["overrides"]) { $o | Add-Member -NotePropertyName overrides -NotePropertyValue ([pscustomobject]@{}) }
            $ov = $o.overrides.PSObject.Properties[$s]
            if ($ov) { $ov.Value | Add-Member -Force -NotePropertyName enabled -NotePropertyValue $false }
            else { $o.overrides | Add-Member -NotePropertyName $s -NotePropertyValue ([pscustomobject]@{ enabled = $false }) }
        }
    }
    if (-not $o.PSObject.Properties["version"]) { $o | Add-Member -NotePropertyName version -NotePropertyValue 1 }
    [IO.File]::WriteAllText($path, ($o | ConvertTo-Json -Depth 32), $Utf8)
}


# --- Personal Disc v3.0.1 scripts, in each game copy nEVR runs ---
$PdScripts = [ordered]@{
    "351c49438bd38225.dll" = "5421de8a34703d9872df0fa3841443eee8a28577fb50461cc5c01e2911bcd911"
    "38965d90a823f03f.dll" = "deca1e86cd437116a1afab07bcf228274d9d51274b385a92ab7568d346759c75"
}
function Sha($path) { if (Test-Path -LiteralPath $path) { (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLower() } else { "" } }
# The game's bin\win10 folders nEVR runs: nevr-install.txt (nEVR started directly), each launcher version's
# structure.json and the launcher's nevr-root.json, plus -GameBin.
function Game-Bins {
    $found = New-Object System.Collections.Generic.List[string]
    foreach ($b in $GameBin) { $found.Add($b) }
    $txt = Join-Path $Root "installer\nevr-install.txt"
    if (Test-Path $txt) { foreach ($l in Get-Content $txt) { if ($l -match '^game_dir=(.+)$') { $found.Add($Matches[1].Trim()) } } }
    $files = @()
    if (Test-Path $LauncherRoot) {
        $files += @(Get-ChildItem $LauncherRoot -Directory | ForEach-Object { Join-Path $_.FullName "structure.json" })
        $files += Join-Path (Split-Path -Parent $LauncherRoot) "nevr-root.json"
    }
    foreach ($f in $files) {
        if (-not (Test-Path $f)) { continue }
        try { $o = Get-Content -Raw $f | ConvertFrom-Json } catch { continue }
        foreach ($k in "bin", "from") { if ($o.PSObject.Properties[$k] -and $o.$k) { $found.Add([string]$o.$k) } }
    }
    $seen = @{}
    foreach ($b in $found) {
        $full = $b.Replace('/', '\')
        if (-not (Test-Path (Join-Path $full "echovr.exe"))) { continue }
        $full = (Resolve-Path $full).Path.TrimEnd('\')
        if (-not $seen.ContainsKey($full.ToLower())) { $seen[$full.ToLower()] = $true; $full }
    }
}
# Puts the two scripts in (the game's own kept as <name>.echotablet-original), or back out on -Uninstall.
function Install-PersonalDisc($bin) {
    $dir = Join-Path $bin "scripts"
    if (-not (Test-Path $dir)) { return "no scripts folder, skipped" }
    $done = @()
    foreach ($n in $PdScripts.Keys) {
        $live = Join-Path $dir $n
        $orig = "$live.echotablet-original"
        if ($Uninstall) {
            if (Test-Path $orig) { Move-Item -Force $orig $live; $done += "$n restored" }
            continue
        }
        if ((Sha $live) -eq $PdScripts[$n]) { $done += "$n already v3.0.1"; continue }
        if ((Test-Path $live) -and -not (Test-Path $orig)) { Copy-Item $live $orig }
        Copy-Item -Force (Join-Path $tmp "personaldisc\$n") $live
        $done += "$n installed"
    }
    if ($done.Count -eq 0) { return "nothing to restore" }
    return ($done -join ", ")
}

try {
    foreach ($t in $targets) {
        $plugins = Join-Path $t.Dir "plugins"
        if ($Uninstall) {
            Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $plugins $Dll)
        } else {
            New-Item -ItemType Directory -Force $plugins | Out-Null
            Copy-Item -Force (Join-Path $tmp "plugins\$Dll") $plugins
            if ($Ini) {
                $iniDest = Join-Path $plugins $Ini
                if (-not (Test-Path $iniDest)) { Copy-Item (Join-Path $tmp "plugins\$Ini") $iniDest }   # keep existing levels
            }
        }
        $dropped = Merge-Config (Join-Path $t.Dir "config.yaml") (-not $t.Launcher)
        if ($t.Launcher) { Merge-LauncherMods $t.Dir }
        $kind = if ($t.Launcher) { "launcher version $(Split-Path -Leaf $t.Dir)" } else { "nEVR" }
        if ($Uninstall) {
            $kept = if ($Ini) { "; $Ini kept" } else { "" }
            Write-Host "$Name removed from $kind ($($t.Dir))$kept, local plugins stay on." -ForegroundColor Green
        } else {
            Write-Host "$Name $ver installed in $kind ($($t.Dir))" -ForegroundColor Green
            $withIni = if ($Ini) { " (+ $Ini)" } else { "" }
            Write-Host "  plugins\: $Dll$withIni, config.yaml: local plugins on, $Name listed"
            if ($t.Launcher) { Write-Host "  launcher-mods.json: $Name added as a mod from disk (on)" }
            if ($dropped) { Write-Host "  $Other's entry was taken out: only one of $Name and $Other can be on" }
        }
    }
    $bins = if ($Tablet) { @(Game-Bins) } else { @() }
    if ($Tablet -and $bins.Count -eq 0) { Write-Host "Personal Disc: no nEVR game folder found (pass -GameBin <game>\bin\win10)." -ForegroundColor Yellow }    foreach ($b in $bins) {
        try {
            $r = Install-PersonalDisc $b
            Write-Host "Personal Disc v3.0.1 in ${b}: $r" -ForegroundColor Green
        } catch {
            Write-Host "Personal Disc v3.0.1 in ${b}: FAILED ($($_.Exception.Message)); run the installer as administrator" -ForegroundColor Yellow
        }
    }
} finally { if ($tmp) { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue } }
if (-not $Uninstall) { Write-Host "Start Echo VR (directly with nEVR, or from the launcher: $Name is on its Mods page)." }
