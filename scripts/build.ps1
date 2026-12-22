# -GameDir: the Soulash 2 folder whose SoulashExtender\Plugins receives the real
# plugin DLLs after every build (owner's instruction, 2026-10-24). Defaults to
# SOULASH2_GAME_DIR, then the known Steam location. Only *.dll files from
# .build\plugins are copied, only into that one subfolder; nothing else in the
# game folder is read or written. Pass -GameDir '' to skip the copy.
param(
    [string]$GameDir = $(if ($env:SOULASH2_GAME_DIR) { $env:SOULASH2_GAME_DIR } else { 'D:\games\Steam\steamapps\common\Soulash 2' }),
    [string]$BuildDirectory
)

$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
$outputDirectory = if ($BuildDirectory) {
    $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildDirectory)
} else {
    Join-Path $repoRoot '.build'
}
New-Item -ItemType Directory -Path $outputDirectory -Force | Out-Null

foreach ($tool in @('cl.exe', 'link.exe', 'dumpbin.exe', 'ml64.exe')) {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw "$tool was not found on PATH. Run this script from an x64 Visual Studio developer prompt."
    }
}

$includeDirectory = Join-Path $repoRoot 'include'
$sourceDirectory = Join-Path $repoRoot 'src'
$testDirectory = Join-Path $repoRoot 'tests'
$objectDirectory = $outputDirectory + '\'
$proxyPath = Join-Path $outputDirectory 'BugSplat64.dll'
$proxyImportLibraryPath = Join-Path $outputDirectory 'BugSplat64_proxy.lib'
$syntheticExtenderPath = Join-Path $outputDirectory 'SyntheticExtender.dll'
$proxyObjectPath = Join-Path $outputDirectory 'bugsplat_proxy.obj'
$proxyDiagnosticsObjectPath = Join-Path $outputDirectory 'proxy_diagnostics.obj'
$proxyModuleRuntimeObjectPath = Join-Path $outputDirectory 'proxy_module_runtime.obj'
$proxyManifestObjectPath = Join-Path $outputDirectory 'proxy_manifest.obj'
$fakeOriginalPath = Join-Path $outputDirectory 'BugSplat64_original.dll'
$diagnosticsPath = Join-Path $outputDirectory 'SoulashDiagnostics.dll'
$hostPath = Join-Path $outputDirectory 'native-module-host.exe'
$testsPath = Join-Path $outputDirectory 'native-tests.exe'
$syntheticModulesDirectory = Join-Path $outputDirectory 'synthetic-modules'
$syntheticModuleNativeDirectory = Join-Path $syntheticModulesDirectory 'native'
$syntheticNativeModulePath = Join-Path $syntheticModuleNativeDirectory 'SyntheticNativeModule.dll'
New-Item -ItemType Directory -Path $syntheticModuleNativeDirectory -Force | Out-Null

# Lua is a build-time prerequisite fetched from lua.org (not stored in this repo).
$luaSource = Join-Path $repoRoot 'third_party\lua-5.4.9\src'
if (-not (Test-Path -LiteralPath (Join-Path $luaSource 'lua.h'))) {
    throw @"
Lua 5.4.9 sources are required to build the script sandbox but were not found.
  Official download page : https://www.lua.org/ftp/
  Tarball                : https://www.lua.org/ftp/lua-5.4.9.tar.gz
  Expected SHA-256       : 2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6
Run .\scripts\fetch-lua.ps1 (downloads and verifies it), or unpack the tarball so
that $luaSource\lua.h exists.
"@
}

# Only the interpreter core and the safe libraries. io, os, package (loadlib),
# debug and the standalone programs are deliberately never compiled.
$luaObjectDirectory = Join-Path $outputDirectory 'lua'
New-Item -ItemType Directory -Path $luaObjectDirectory -Force | Out-Null
$luaFiles = 'lapi','lauxlib','lbaselib','lcode','lctype','ldebug','ldo','ldump','lfunc','lgc',
    'llex','lmathlib','lmem','lobject','lopcodes','lparser','lstate','lstring','lstrlib',
    'ltable','ltablib','ltm','lundump','lutf8lib','lvm','lzio' | ForEach-Object { Join-Path $luaSource "$_.c" }
& cl.exe /nologo /TC /O2 /W3 /MT /c /I $luaSource "/Fo$luaObjectDirectory\" @luaFiles | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'Compiling Lua failed.' }
$luaObjects = Get-ChildItem -LiteralPath $luaObjectDirectory -Filter *.obj | ForEach-Object { $_.FullName }

$sandboxObjectPath = Join-Path $outputDirectory 'script_sandbox.obj'
$conditionsObjectPath = Join-Path $outputDirectory 'conditions.obj'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /c /I $sourceDirectory `
    "/Fo$conditionsObjectPath" (Join-Path $sourceDirectory 'conditions.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling the conditions evaluator failed.' }
$effectsObjectPath = Join-Path $outputDirectory 'effects.obj'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /c /I $sourceDirectory `
    "/Fo$effectsObjectPath" (Join-Path $sourceDirectory 'effects.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling the effects loader failed.' }
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /c /I $luaSource /I $sourceDirectory `
    "/Fo$sandboxObjectPath" (Join-Path $sourceDirectory 'script_sandbox.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling the script sandbox failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /I $includeDirectory /I $sourceDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $sourceDirectory 'manifest.cpp') `
    (Join-Path $sourceDirectory 'x64_length.cpp') `
    (Join-Path $sourceDirectory 'conditions.cpp') `
    (Join-Path $sourceDirectory 'effects.cpp') `
    (Join-Path $testDirectory 'tests.cpp') `
    $sandboxObjectPath @luaObjects `
    /Fe:$testsPath
if ($LASTEXITCODE -ne 0) { throw 'Building native-tests.exe failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /I $includeDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $sourceDirectory 'manifest.cpp') `
    (Join-Path $sourceDirectory 'native_module_host.cpp') `
    /Fe:$hostPath
if ($LASTEXITCODE -ne 0) { throw 'Building native-module-host.exe failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $sourceDirectory 'diagnostics.cpp') `
    /Fe:$diagnosticsPath /link bcrypt.lib
if ($LASTEXITCODE -ne 0) { throw 'Building SoulashDiagnostics.dll failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD `
    "/Fo$objectDirectory" `
    (Join-Path $testDirectory 'fake_bugsplat.cpp') `
    /Fe:$fakeOriginalPath
if ($LASTEXITCODE -ne 0) { throw 'Building fake BugSplat DLL failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $testDirectory 'synthetic_native_module.cpp') `
    /Fe:$syntheticNativeModulePath
if ($LASTEXITCODE -ne 0) { throw 'Building synthetic native module failed.' }

$pluginDirectory = Join-Path $outputDirectory 'plugin-dir'
New-Item -ItemType Directory -Path $pluginDirectory -Force | Out-Null
$v3PluginPath = Join-Path $pluginDirectory 'Test.PluginA.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $testDirectory 'synthetic_v3_plugin.cpp') `
    /Fe:$v3PluginPath
if ($LASTEXITCODE -ne 0) { throw 'Building synthetic v3 plugin failed.' }
Copy-Item -LiteralPath $v3PluginPath -Destination (Join-Path $pluginDirectory 'Test.PluginB.dll') -Force
Copy-Item -LiteralPath $syntheticNativeModulePath -Destination (Join-Path $pluginDirectory 'Test.LegacyV2.dll') -Force
# Not a valid plugin id (space), must be skipped by discovery without failing.
Copy-Item -LiteralPath $v3PluginPath -Destination (Join-Path $pluginDirectory 'bad name.dll') -Force

# Real plugins (shipped separately, never part of the synthetic plugin-dir tests).
$realPluginDirectory = Join-Path $outputDirectory 'plugins'
New-Item -ItemType Directory -Path $realPluginDirectory -Force | Out-Null
$abilityBarProbePath = Join-Path $realPluginDirectory 'AbilityBarProbe.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\ability_bar_probe\ability_bar_probe.cpp') `
    /Fe:$abilityBarProbePath
if ($LASTEXITCODE -ne 0) { throw 'Building the ability-bar probe plugin failed.' }
$probeExports = & dumpbin.exe /nologo /exports $abilityBarProbePath
if ($LASTEXITCODE -ne 0 -or ($probeExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'AbilityBarProbe.dll does not export SoulashExtenderPluginLoad.'
}
$abilityBarWheelPath = Join-Path $realPluginDirectory 'AbilityBarWheel.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\ability_bar_wheel\ability_bar_wheel.cpp') `
    /Fe:$abilityBarWheelPath
if ($LASTEXITCODE -ne 0) { throw 'Building the ability-bar wheel plugin failed.' }
$wheelExports = & dumpbin.exe /nologo /exports $abilityBarWheelPath
if ($LASTEXITCODE -ne 0 -or ($wheelExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'AbilityBarWheel.dll does not export SoulashExtenderPluginLoad.'
}
$testBotPath = Join-Path $realPluginDirectory 'TestBot.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\test_bot\test_bot.cpp') `
    /Fe:$testBotPath
if ($LASTEXITCODE -ne 0) { throw 'Building the test bot plugin failed.' }
$testBotExports = & dumpbin.exe /nologo /exports $testBotPath
if ($LASTEXITCODE -ne 0 -or ($testBotExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'TestBot.dll does not export SoulashExtenderPluginLoad.'
}
$triggersPath = Join-Path $realPluginDirectory 'Triggers.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory /I $sourceDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\triggers\triggers.cpp') `
    (Join-Path $sourceDirectory 'conditions.cpp') `
    (Join-Path $sourceDirectory 'effects.cpp') `
    /Fe:$triggersPath
if ($LASTEXITCODE -ne 0) { throw 'Building the triggers plugin failed.' }
$triggersExports = & dumpbin.exe /nologo /exports $triggersPath
if ($LASTEXITCODE -ne 0 -or ($triggersExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'Triggers.dll does not export SoulashExtenderPluginLoad.'
}
$variantsPath = Join-Path $realPluginDirectory 'Variants.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\variants\variants.cpp') `
    /Fe:$variantsPath
if ($LASTEXITCODE -ne 0) { throw 'Building the variants plugin failed.' }
$variantsExports = & dumpbin.exe /nologo /exports $variantsPath
if ($LASTEXITCODE -ne 0 -or ($variantsExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'Variants.dll does not export SoulashExtenderPluginLoad.'
}
$magicScalingPath = Join-Path $realPluginDirectory 'MagicScaling.dll'
$collisionObject = Join-Path $objectDirectory 'knockback_collision.obj'
& ml64.exe /nologo /c "/Fo$collisionObject" (Join-Path $repoRoot 'plugins\magic_scaling\collision.asm')
if ($LASTEXITCODE -ne 0) { throw 'Assembling the knockback collision bridge failed.' }
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory /I $sourceDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\magic_scaling\magic_scaling.cpp') `
    (Join-Path $sourceDirectory 'conditions.cpp') `
    $collisionObject `
    /Fe:$magicScalingPath
if ($LASTEXITCODE -ne 0) { throw 'Building the magic scaling plugin failed.' }
$magicScalingExports = & dumpbin.exe /nologo /exports $magicScalingPath
if ($LASTEXITCODE -ne 0 -or ($magicScalingExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'MagicScaling.dll does not export SoulashExtenderPluginLoad.'
}
$abilityPassivesPath = Join-Path $realPluginDirectory 'AbilityPassives.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory /I $sourceDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\ability_passives\ability_passives.cpp') `
    (Join-Path $sourceDirectory 'conditions.cpp') `
    /Fe:$abilityPassivesPath
if ($LASTEXITCODE -ne 0) { throw 'Building the ability passives plugin failed.' }
$abilityPassivesExports = & dumpbin.exe /nologo /exports $abilityPassivesPath
if ($LASTEXITCODE -ne 0 -or ($abilityPassivesExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'AbilityPassives.dll does not export SoulashExtenderPluginLoad.'
}
$effectValuesPath = Join-Path $realPluginDirectory 'EffectValues.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory /I $sourceDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\effect_values\effect_values.cpp') `
    (Join-Path $sourceDirectory 'conditions.cpp') `
    /Fe:$effectValuesPath
if ($LASTEXITCODE -ne 0) { throw 'Building the effect values plugin failed.' }
$effectValuesExports = & dumpbin.exe /nologo /exports $effectValuesPath
if ($LASTEXITCODE -ne 0 -or ($effectValuesExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'EffectValues.dll does not export SoulashExtenderPluginLoad.'
}
$extraEffectsPath = Join-Path $realPluginDirectory 'ExtraEffects.dll'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /LD /I $includeDirectory /I $sourceDirectory `
    "/Fo$objectDirectory" `
    (Join-Path $repoRoot 'plugins\extra_effects\extra_effects.cpp') `
    (Join-Path $sourceDirectory 'conditions.cpp') `
    /Fe:$extraEffectsPath
if ($LASTEXITCODE -ne 0) { throw 'Building the extra effects plugin failed.' }
$extraEffectsExports = & dumpbin.exe /nologo /exports $extraEffectsPath
if ($LASTEXITCODE -ne 0 -or ($extraEffectsExports -join "`n") -notmatch 'SoulashExtenderPluginLoad') {
    throw 'ExtraEffects.dll does not export SoulashExtenderPluginLoad.'
}
# INI templates ship next to the DLLs; an existing INI at the destination is kept.
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\ability_bar_wheel\AbilityBarWheel.ini') `
    -Destination (Join-Path $realPluginDirectory 'AbilityBarWheel.ini') -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\test_bot\TestBot.ini') `
    -Destination (Join-Path $realPluginDirectory 'TestBot.ini') -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\test_bot\TestBot.script') `
    -Destination (Join-Path $realPluginDirectory 'TestBot.script') -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\triggers\Triggers.ini') `
    -Destination (Join-Path $realPluginDirectory 'Triggers.ini') -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\variants\Variants.ini') `
    -Destination (Join-Path $realPluginDirectory 'Variants.ini') -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\magic_scaling\MagicScaling.ini') `
    -Destination (Join-Path $realPluginDirectory 'MagicScaling.ini') -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\ability_passives\AbilityPassives.ini') `
    -Destination (Join-Path $realPluginDirectory 'AbilityPassives.ini') -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\effect_values\EffectValues.ini') `
    -Destination (Join-Path $realPluginDirectory 'EffectValues.ini') -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'plugins\extra_effects\ExtraEffects.ini') `
    -Destination (Join-Path $realPluginDirectory 'ExtraEffects.ini') -Force

# Deploy the real plugins into the game's SoulashExtender\Plugins folder.
if ($GameDir) {
    if (Test-Path -LiteralPath (Join-Path $GameDir 'Soulash 2.exe')) {
        $gamePluginDirectory = Join-Path $GameDir 'SoulashExtender\Plugins'
        New-Item -ItemType Directory -Path $gamePluginDirectory -Force | Out-Null
        $pins = [ordered]@{}
        foreach ($dll in Get-ChildItem -LiteralPath $realPluginDirectory -Filter *.dll) {
            $deployed = Join-Path $gamePluginDirectory $dll.Name
            Copy-Item -LiteralPath $dll.FullName -Destination $deployed -Force
            # Pin what is actually in the game folder, and only once the copy succeeded.
            $pins[$dll.BaseName] = (Get-FileHash -Algorithm SHA256 -LiteralPath $deployed).Hash.ToLowerInvariant()
            Write-Output ("Deployed {0} -> {1}" -f $dll.Name, $gamePluginDirectory)
        }
        # Every rebuild changes the hashes; with [Plugins] RequireHash=1 the game's
        # SoulashExtender.ini (the extender's config, in the game folder) must carry
        # them or the plugins are refused (error=5).
        # Owner-authorised (2026-11-05): update ONLY these keys of [PluginHashes];
        # everything else in the INI stays as it is (previous file kept as .bak).
        . (Join-Path $PSScriptRoot 'plugin-pins.ps1')
        $gameIni = Join-Path $GameDir 'SoulashExtender.ini'
        try {
            foreach ($change in Update-PluginPins -IniPath $gameIni -Pins $pins) {
                switch ($change.Action) {
                    'updated' { Write-Output ("Pinned  {0}: {1} -> {2}" -f $change.Name, $change.Old.Substring(0, [Math]::Min(8, $change.Old.Length)), $change.New.Substring(0, 8)) }
                    'added' { Write-Output ("Pinned  {0}: (new) -> {1}" -f $change.Name, $change.New.Substring(0, 8)) }
                    default { Write-Output ("Pinned  {0}: unchanged ({1})" -f $change.Name, $change.New.Substring(0, 8)) }
                }
            }
        }
        catch {
            Write-Warning "Could not update [PluginHashes]: $($_.Exception.Message)"
            Write-Output 'Paste into [PluginHashes] of the game''s SoulashExtender.ini (RequireHash=1):'
            foreach ($name in $pins.Keys) { Write-Output ("  {0}={1}" -f $name, $pins[$name]) }
        }
        # TestBot scripts are NOT deployed (the owner copies one in when using the bot);
        # the example is in .build\plugins\TestBot.script.
        foreach ($ini in Get-ChildItem -LiteralPath $realPluginDirectory -Filter *.ini) {
            $target = Join-Path $gamePluginDirectory $ini.Name
            if (-not (Test-Path -LiteralPath $target)) {
                Copy-Item -LiteralPath $ini.FullName -Destination $target
                Write-Output ("Deployed {0} (template; edit it to enable the plugin)" -f $ini.Name)
                continue
            }
            # Existing INI: keep the user's values, append any key the template
            # has gained (with its comment lines) so every option is visible.
            $existing = Get-Content -LiteralPath $target
            $present = @{}
            foreach ($line in $existing) {
                if ($line -match '^\s*([A-Za-z][A-Za-z0-9_]*)\s*=') { $present[$Matches[1].ToLowerInvariant()] = $true }
            }
            $pending = @()
            $additions = @()
            foreach ($line in Get-Content -LiteralPath $ini.FullName) {
                if ($line -match '^\s*;') { $pending += $line; continue }
                if ($line -match '^\s*([A-Za-z][A-Za-z0-9_]*)\s*=') {
                    if (-not $present.ContainsKey($Matches[1].ToLowerInvariant())) { $additions += $pending + $line }
                }
                $pending = @()
            }
            if ($additions.Count -gt 0) {
                [System.IO.File]::AppendAllLines($target, [string[]]$additions, [System.Text.Encoding]::ASCII)
                Write-Output ("Updated {0}: added {1} new option line(s), existing values kept" -f $ini.Name, ($additions | Where-Object { $_ -match '=' }).Count)
            }
        }
    }
    else {
        Write-Output "SKIP: no 'Soulash 2.exe' in '$GameDir'; plugins not deployed (set SOULASH2_GAME_DIR or -GameDir)."
    }
}

$proxyPluginServicesObjectPath = Join-Path $outputDirectory 'proxy_plugin_services.obj'
$proxyX64ObjectPath = Join-Path $outputDirectory 'proxy_x64_length.obj'
$proxySha256ObjectPath = Join-Path $outputDirectory 'proxy_sha256.obj'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /c `
    "/Fo$proxySha256ObjectPath" (Join-Path $sourceDirectory 'sha256.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling shared SHA-256 failed.' }
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /I $includeDirectory /c `
    "/Fo$proxyX64ObjectPath" (Join-Path $sourceDirectory 'x64_length.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling x64 length decoder failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /I $includeDirectory /c `
    "/Fo$proxyPluginServicesObjectPath" (Join-Path $sourceDirectory 'plugin_services.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling plugin services failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /I $includeDirectory /c `
    "/Fo$proxyObjectPath" (Join-Path $sourceDirectory 'bugsplat_proxy.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling proxy thunks failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /c /DSOULASH_DIAGNOSTICS_EMBEDDED /I $includeDirectory `
    "/Fo$proxyDiagnosticsObjectPath" (Join-Path $sourceDirectory 'diagnostics.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling embedded diagnostics failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /I $includeDirectory /c `
    "/Fo$proxyModuleRuntimeObjectPath" (Join-Path $sourceDirectory 'module_runtime.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling opt-in module runtime failed.' }

& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /I $includeDirectory /c `
    "/Fo$proxyManifestObjectPath" (Join-Path $sourceDirectory 'manifest.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling proxy manifest parser failed.' }

$proxyUpdateGuardObjectPath = Join-Path $outputDirectory 'proxy_update_guard.obj'
& cl.exe /nologo /std:c++17 /EHsc /W4 /WX /I $includeDirectory /c `
    "/Fo$proxyUpdateGuardObjectPath" (Join-Path $sourceDirectory 'update_guard.cpp')
if ($LASTEXITCODE -ne 0) { throw 'Compiling the update guard failed.' }

& link.exe /nologo /dll /machine:x64 `
    "/def:$sourceDirectory\bugsplat_proxy.def" `
    "/implib:$proxyImportLibraryPath" "/out:$proxyPath" `
    $proxyObjectPath $proxyDiagnosticsObjectPath `
    $proxyModuleRuntimeObjectPath $proxyManifestObjectPath `
    $proxyPluginServicesObjectPath $proxyX64ObjectPath $proxySha256ObjectPath `
    $proxyUpdateGuardObjectPath `
    $sandboxObjectPath $conditionsObjectPath $effectsObjectPath @luaObjects bcrypt.lib
if ($LASTEXITCODE -ne 0) { throw 'Building BugSplat64.dll proxy failed.' }

& link.exe /nologo /dll /noentry /machine:x64 /ignore:4001 `
    "/def:$testDirectory\synthetic_extender.def" `
    "/out:$syntheticExtenderPath"
if ($LASTEXITCODE -ne 0) { throw 'Building synthetic extender forwarder DLL failed.' }

$expectedExports = @(
    '?sendAdditionalFile@MiniDmpSender@@QEAAXPEB_W@Z',
    '??1MiniDmpSender@@UEAA@XZ',
    '??0MiniDmpSender@@QEAA@PEB_W000K@Z',
    '?setGuardByteBufferSize@MiniDmpSender@@QEAAHH@Z'
)
$proxyExports = & dumpbin.exe /nologo /exports $proxyPath
if ($LASTEXITCODE -ne 0) { throw 'Inspecting BugSplat64.dll exports failed.' }
foreach ($symbol in $expectedExports) {
    if (($proxyExports -join "`n") -notmatch [regex]::Escape($symbol)) {
        throw "Proxy is missing expected export $symbol."
    }
}
$exportRows = @($proxyExports | Where-Object { $_ -match '^\s+\d+\s+\d+\s+' })
if ($exportRows.Count -ne 4) {
    throw "Proxy must export exactly four symbols; found $($exportRows.Count)."
}

$proxyImports = & dumpbin.exe /nologo /imports $proxyPath
if ($LASTEXITCODE -ne 0) { throw 'Inspecting BugSplat64.dll imports failed.' }
if (($proxyExports -join "`n") -match '\(forwarded to') {
    throw 'Proxy exports must be ABI-preserving wrapper thunks, not linker forwarders.'
}
if (($proxyImports -join "`n") -match 'BugSplat64_original') {
    throw 'Proxy unexpectedly has a static import of BugSplat64_original.dll.'
}

$syntheticExtenderExports = & dumpbin.exe /nologo /exports $syntheticExtenderPath
if ($LASTEXITCODE -ne 0) { throw 'Inspecting synthetic extender exports failed.' }
foreach ($symbol in $expectedExports) {
    $forwarderPattern = (
        [regex]::Escape($symbol) +
        '\s+\(forwarded to\s+BugSplat64_original\.' +
        [regex]::Escape($symbol) +
        '\)'
    )
    if (($syntheticExtenderExports -join "`n") -notmatch $forwarderPattern) {
        throw "Synthetic extender is missing forwarder $symbol."
    }
}

Write-Output "Built x64 artifacts in $outputDirectory"
