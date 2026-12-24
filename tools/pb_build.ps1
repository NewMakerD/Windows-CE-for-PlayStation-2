<#
.SYNOPSIS
    Build the PS2CE Windows CE image with Platform Builder 3.0 in the VM.

.DESCRIPTION
    Copies bsp\PS2 into the running Windows 2000 VM with vmrun (the shared
    folder is not used: VMware keeps files the guest reads open and the host
    then cannot edit them), runs tools\pb_build_guest.cmd there
    ("wince MIPS R4100 CE MINKERN PS2") and copies NK.BIN, nk.map and the
    logs back to out\ce, and the PE modules of the image to out\ce\modules
    (for tools\r5900scan.py). ceboot.elf is put next to NK.BIN, so out\ce
    can be run in PCSX2 or copied to a USB stick as is.

.PARAMETER Mode
    full  - sysgen + platform + image (first build, OS component changes)
    quick - platform + image only (OAL changes)

.PARAMETER Project
    Platform Builder configuration: IESAMPLE (desktop shell, default) or
    MINKERN (kernel only).

.PARAMETER NoR5900Fix
    Leave the modules as built. By default tools\r5900fix.py (run with the
    python3 of WSL Ubuntu) rewrites the loops the R5900 short-loop erratum
    hits and puts the SYNC.P the R5900 needs into the kernel's COP0 code
    (tools\r5900cop0.py); the modules go back to the VM and makeimg builds
    the image again (tools\pb_makeimg_guest.cmd); the report goes to
    out\ce\r5900fix.txt.
#>
param(
    [ValidateSet('full', 'quick')]
    [string]$Mode = 'full',
    [ValidateSet('IESAMPLE', 'MINKERN', 'MINSHELL', 'MINWMGR', 'MINGDI', 'MAXALL')]
    [string]$Project = 'IESAMPLE',
    [string]$GuestUser = 'Administrator',
    [string]$GuestPassword = '',
    [int]$TimeoutSeconds = 3600,
    [switch]$NoR5900Fix
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$bspRoot = Join-Path $repoRoot 'bsp\PS2'
$outDir = Join-Path $repoRoot 'out\ce'
$guestPlatform = 'C:\WINCE300\PLATFORM\PS2'
$vmrun = 'C:\Program Files (x86)\VMware\VMware Workstation\vmrun.exe'

$vmx = & $vmrun -T ws list | Where-Object { $_ -match '\.vmx$' } | Select-Object -First 1
if (-not $vmx) {
    throw 'The Windows 2000 VM is not running.'
}
$passwordArgument = if ($GuestPassword) { $GuestPassword } else { '""' }
$auth = @('-T', 'ws', '-gu', $GuestUser, '-gp', $passwordArgument)

function Invoke-Guest([string]$CommandLine) {
    & $vmrun @auth runProgramInGuest $vmx 'C:\WINNT\system32\cmd.exe' "/c $CommandLine > C:\ps2ce_cmd.txt 2>&1" 2>&1 | Out-Null
}

function ConvertTo-Crlf([string]$Text) {
    return ($Text -replace "`r`n", "`n") -replace "`n", "`r`n"
}

function Write-IfChanged([string]$Path, [string]$Text) {
    if ((Test-Path $Path) -and [System.IO.File]::ReadAllText($Path) -eq $Text) {
        return
    }
    [System.IO.File]::WriteAllText($Path, $Text, [System.Text.Encoding]::ASCII)
}

# The boot protocol header is shared with ceboot; the Windows CE tools and the
# Windows 2000 command interpreter want CRLF line endings.
$sharedHeader = [System.IO.File]::ReadAllText((Join-Path $repoRoot 'common\ps2ce_boot.h'))
Write-IfChanged (Join-Path $bspRoot 'INC\ps2ce_boot.h') (ConvertTo-Crlf $sharedHeader)
$soundProtocol = [System.IO.File]::ReadAllText((Join-Path $repoRoot 'common\ps2snd_proto.h'))
Write-IfChanged (Join-Path $bspRoot 'INC\ps2snd_proto.h') (ConvertTo-Crlf $soundProtocol)
$crlfFiles = @(Get-ChildItem $bspRoot -Recurse -File) +
    @(Get-Item (Join-Path $PSScriptRoot 'pb_build_guest.cmd')) +
    @(Get-Item (Join-Path $PSScriptRoot 'pb_makeimg_guest.cmd'))
foreach ($file in $crlfFiles) {
    Write-IfChanged $file.FullName (ConvertTo-Crlf ([System.IO.File]::ReadAllText($file.FullName)))
}

# Fresh copy of the platform sources in the guest.
Invoke-Guest "if exist $guestPlatform rmdir /s /q $guestPlatform"
& $vmrun @auth createDirectoryInGuest $vmx $guestPlatform 2>&1 | Out-Null
$directories = Get-ChildItem $bspRoot -Recurse -Directory | Sort-Object { $_.FullName.Length }
foreach ($directory in $directories) {
    $relative = $directory.FullName.Substring($bspRoot.Length)
    & $vmrun @auth createDirectoryInGuest $vmx ($guestPlatform + $relative) 2>&1 | Out-Null
}
$files = Get-ChildItem $bspRoot -Recurse -File
foreach ($file in $files) {
    $relative = $file.FullName.Substring($bspRoot.Length)
    & $vmrun @auth copyFileFromHostToGuest $vmx $file.FullName ($guestPlatform + $relative)
}
Write-Host "PS2CE: copied $($files.Count) platform files to the VM"

& $vmrun @auth copyFileFromHostToGuest $vmx (Join-Path $PSScriptRoot 'pb_build_guest.cmd') 'C:\ps2ce_pb_build.cmd'
& $vmrun @auth deleteFileInGuest $vmx 'C:\ps2ce_pb_build.done' 2>&1 | Out-Null
# Without redirected standard handles cmd.exe started through vmrun -noWait
# exits at once, so its console output goes to a file in the guest.
& $vmrun @auth runProgramInGuest $vmx -noWait 'C:\WINNT\system32\cmd.exe' "/c C:\ps2ce_pb_build.cmd $Mode $Project > C:\ps2ce_pb_console.txt 2>&1"
Write-Host "PS2CE: $Mode build of $Project started in the VM..."

$started = Get-Date
do {
    Start-Sleep -Seconds 10
    $state = "$(& $vmrun @auth fileExistsInGuest $vmx 'C:\ps2ce_pb_build.done' 2>&1)"
    $finished = $state -match 'exists' -and $state -notmatch 'not'
    $elapsed = ((Get-Date) - $started).TotalSeconds
} until ($finished -or $elapsed -gt $TimeoutSeconds)

New-Item -ItemType Directory -Force -Path $outDir | Out-Null
foreach ($name in 'NK.BIN', 'nk.map', 'pb_build.log', 'platform_build.log', 'cebuild.log') {
    Remove-Item (Join-Path $outDir $name) -ErrorAction SilentlyContinue
    & $vmrun @auth copyFileFromGuestToHost $vmx "C:\ps2ce_out\$name" (Join-Path $outDir $name) 2>&1 | Out-Null
    # The guest clock runs ahead of the host; stamp the copies with host time
    # so make does not see files from the future.
    $copied = Join-Path $outDir $name
    if (Test-Path $copied) {
        (Get-Item $copied).LastWriteTime = Get-Date
    }
}

if (-not $finished) {
    throw "The build did not finish within $TimeoutSeconds s; see out\ce\pb_build.log."
}
Write-Host ("PS2CE: build finished in {0:N0} s" -f $elapsed)

# The PE modules of the image (makeimg lists their sections in the log), for
# tools\r5900scan.py.
$moduleDir = Join-Path $outDir 'modules'
if (Test-Path $moduleDir) {
    Remove-Item $moduleDir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $moduleDir | Out-Null
$buildLog = Join-Path $outDir 'pb_build.log'
if (Test-Path $buildLog) {
    $moduleNames = Select-String -Path $buildLog -Pattern '^\s*(\S+\.(exe|dll|cpl|acm))\s+\.text\s' |
        ForEach-Object { $_.Matches[0].Groups[1].Value.ToLower() } |
        Sort-Object -Unique
    foreach ($name in $moduleNames) {
        & $vmrun @auth copyFileFromGuestToHost $vmx "C:\WINCE300\PS2REL\$name" (Join-Path $moduleDir $name) 2>&1 | Out-Null
    }
    Write-Host "PS2CE: copied $(@($moduleNames).Count) image modules to out\ce\modules"
}

# The R5900 short-loop erratum: rewrite the loops in the modules of the image,
# put them back into the flat release directory and build the image again.
if (-not $NoR5900Fix -and (Test-Path $moduleDir)) {
    $fixedDir = Join-Path $outDir 'modules_fixed'
    if (Test-Path $fixedDir) {
        Remove-Item $fixedDir -Recurse -Force
    }
    $wslRoot = '/mnt/' + $repoRoot.Substring(0, 1).ToLower() + ($repoRoot.Substring(2) -replace '\\', '/')
    $env:WSL_UTF8 = '1'
    $fixOutput = & wsl.exe -d Ubuntu -- python3 "$wslRoot/tools/r5900fix.py" "$wslRoot/out/ce/modules" `
        --out "$wslRoot/out/ce/modules_fixed" --report "$wslRoot/out/ce/r5900fix.txt" 2>&1
    $fixSummary = $fixOutput | Where-Object { $_ -match '^(loops rewritten|COP0 hazards)' }
    if (-not (Test-Path $fixedDir)) {
        throw "r5900fix.py did not run: $($fixOutput -join ' ')"
    }
    foreach ($line in $fixSummary) {
        Write-Host "PS2CE: $line"
    }

    # makeimg takes each module from the file its .bib names - nknodbg.exe for
    # nk.exe, coredllnoprof.dll for coredll.dll, ddi_ps2.dll for ddi.dll - and
    # copies that file over the module name "for debugger". A patched module
    # therefore goes to both names, or makeimg brings the original back.
    $sourceNames = @{}
    Select-String -Path $buildLog -Pattern 'Copying \S+\\([^\\\s]+) to \S+\\([^\\\s]+) for debugger' |
        ForEach-Object { $sourceNames[$_.Matches[0].Groups[2].Value.ToLower()] = $_.Matches[0].Groups[1].Value }
    Invoke-Guest 'attrib -r C:\WINCE300\PS2REL\*.exe & attrib -r C:\WINCE300\PS2REL\*.dll & attrib -r C:\WINCE300\PS2REL\*.cpl & attrib -r C:\WINCE300\PS2REL\*.acm'

    $patched = Get-ChildItem $fixedDir -File | Where-Object { $_.Extension -in '.exe', '.dll', '.cpl', '.acm' }
    foreach ($file in $patched) {
        $targets = @($file.Name)
        $source = $sourceNames[$file.Name.ToLower()]
        if ($source -and $source -ne $file.Name) {
            $targets += $source
        }
        foreach ($target in $targets) {
            & $vmrun @auth copyFileFromHostToGuest $vmx $file.FullName "C:\WINCE300\PS2REL\$target"
            if ($LASTEXITCODE -ne 0) {
                throw "Could not put the patched $($file.Name) into the VM as $target."
            }
        }
    }
    Write-Host "PS2CE: $(@($patched).Count) patched modules back in the VM, makeimg..."

    & $vmrun @auth copyFileFromHostToGuest $vmx (Join-Path $PSScriptRoot 'pb_makeimg_guest.cmd') 'C:\ps2ce_makeimg.cmd'
    & $vmrun @auth deleteFileInGuest $vmx 'C:\ps2ce_makeimg.done' 2>&1 | Out-Null
    & $vmrun @auth runProgramInGuest $vmx -noWait 'C:\WINNT\system32\cmd.exe' "/c C:\ps2ce_makeimg.cmd $Project > C:\ps2ce_makeimg_console.txt 2>&1"
    $started = Get-Date
    do {
        Start-Sleep -Seconds 5
        $state = "$(& $vmrun @auth fileExistsInGuest $vmx 'C:\ps2ce_makeimg.done' 2>&1)"
        $finished = $state -match 'exists' -and $state -notmatch 'not'
    } until ($finished -or ((Get-Date) - $started).TotalSeconds -gt 900)
    foreach ($name in 'NK.BIN', 'makeimg.log') {
        Remove-Item (Join-Path $outDir $name) -ErrorAction SilentlyContinue
        & $vmrun @auth copyFileFromGuestToHost $vmx "C:\ps2ce_out\$name" (Join-Path $outDir $name) 2>&1 | Out-Null
        $copied = Join-Path $outDir $name
        if (Test-Path $copied) {
            (Get-Item $copied).LastWriteTime = Get-Date
        }
    }
    if (-not $finished) {
        throw 'makeimg of the patched modules did not finish; see out\ce\makeimg.log.'
    }
    $check = & wsl.exe -d Ubuntu -- python3 "$wslRoot/tools/r5900scan.py" "$wslRoot/out/ce/modules_fixed" 2>&1 |
        Where-Object { $_ -match '^unsupported instructions' }
    Write-Host "PS2CE: patched modules: $check"

    # The image itself must hold the patched modules (an emulator would not notice).
    $verify = & wsl.exe -d Ubuntu -- python3 "$wslRoot/tools/r5900verify.py" "$wslRoot/out/ce/NK.BIN" `
        "$wslRoot/out/ce/modules_fixed" --original "$wslRoot/out/ce/modules" 2>&1
    $verifyCode = $LASTEXITCODE
    $verify | Set-Content -Path (Join-Path $outDir 'r5900verify.txt') -Encoding UTF8
    if ($verifyCode -ne 0) {
        $verify | Where-Object { $_ -match 'ORIGINAL|not patched' } | ForEach-Object { Write-Host "PS2CE: $_" }
        throw 'NK.BIN still holds unpatched modules; see out\ce\r5900verify.txt.'
    }
    Write-Host 'PS2CE: NK.BIN holds the patched modules (out\ce\r5900verify.txt)'
}

# Put the loader next to the image (PCSX2 host: and USB mass: both look there).
Copy-Item (Join-Path $repoRoot 'out\ceboot.elf') $outDir -Force

$soundModule = Join-Path $repoRoot 'out\PS2SND.IRX'
if (Test-Path -LiteralPath $soundModule) {
    Copy-Item -LiteralPath $soundModule -Destination (Join-Path $outDir 'PS2SND.IRX') -Force
}
$image = Join-Path $outDir 'NK.BIN'
if (Test-Path $image) {
    Write-Host ("PS2CE: {0} ({1:N0} bytes)" -f $image, (Get-Item $image).Length)

    # Boot disc for a PS2 with a modchip: PS2CE.iso (DVD-R, emulators) and
    # PS2CE.bin/.cue (CD-R, Mode 2), with SYSTEM.CNF, the loader and the image.
    $wslRoot = '/mnt/' + $repoRoot.Substring(0, 1).ToLower() + ($repoRoot.Substring(2) -replace '\\', '/')
    $discOutput = & wsl.exe -d Ubuntu -- python3 "$wslRoot/tools/mkiso.py" --elf "$wslRoot/out/ce/ceboot.elf" `
        --nk "$wslRoot/out/ce/NK.BIN" --iso "$wslRoot/out/ce/PS2CE.iso" --bin "$wslRoot/out/ce/PS2CE.bin" 2>&1
    if ($LASTEXITCODE -eq 0) {
        Write-Host "PS2CE: boot disc out\ce\PS2CE.iso (DVD-R) and out\ce\PS2CE.bin/.cue (CD-R)"
    } else {
        Write-Host "PS2CE: no boot disc image: $($discOutput -join ' ')"
    }
    exit 0
}
Write-Host 'PS2CE: no NK.BIN was produced; errors from out\ce\pb_build.log:'
Select-String -Path (Join-Path $outDir 'pb_build.log') -Pattern 'error|unresolved|fatal' |
    Select-Object -First 40 | ForEach-Object { $_.Line.Trim() }
exit 1
