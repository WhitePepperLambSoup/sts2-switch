<#
.SYNOPSIS
  Builds/fetches every native Android library the Switch port needs from OFFICIAL
  sources, so no StS2Launcher APK is required.

.DESCRIPTION
  Produces a folder (default <WorkRoot>\native) holding:

    libgodot_android.so                                  Godot <GodotVersion>-stable, built here
                                                         (platform=android target=template_release
                                                         arch=arm64 module_mono_enabled=yes, no Swappy)
                                                         plus one source edit (tools\apply_engine_patches.py)
    libc++_shared.so                                     from the same NDK the engine was built with
    libGodotFmod.android.template_release.arm64.so       official utopia-rise/fmod-gdextension release
    libfmod.so, libfmodstudio.so                         FMOD runtime shipped in that release
    libspine_godot.android.template_release.arm64.so     official spine-godot GDExtension release

  The FMOD and Spine releases are checked against the game: their Windows
  binaries must be byte-identical to the ones in the Steam install, which
  proves the Android binaries next to them are the same release the game uses.

  Then build the Switch folder with:
    scripts\build-windows-native.ps1 -NativeDir <that folder>

  Why the stock engine works: the Steam install's GodotSharp.dll is the stock
  NuGet build of Godot <GodotVersion>-stable, and the Switch wrapper only reaches
  the engine through its standard JNI entry points (source/patch.c is empty).

  Swappy is left out on purpose: it waits on an Android Choreographer that does
  not exist on Switch and deadlocks on swapchain recreation (source/main.c).

  WorkRoot must not contain spaces (SCons + the NDK clang driver).
#>
param(
  [string]$SteamDir     = "C:\Program Files (x86)\Steam\steamapps\common\Slay the Spire 2",
  [string]$WorkRoot     = "",
  [string]$OutDir       = "",
  [string]$GodotVersion = "4.5.1",
  [string]$FmodRelease  = "6.1.0-4.5.0",
  [string]$SpineVersion = "4.2",
  [int]$Jobs            = 0
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
function Say($m)  { Write-Host "`n== $m ==" -ForegroundColor Cyan }
function Ok($m)   { Write-Host "   [OK] $m" -ForegroundColor Green }
function Warn($m) { Write-Host "   [WARN] $m" -ForegroundColor Yellow }

$Repo = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if ([string]::IsNullOrWhiteSpace($WorkRoot)) { $WorkRoot = (Split-Path -Qualifier $Repo) + "\sts2build" }
if ($WorkRoot -match '\s') { throw "WorkRoot must not contain spaces: $WorkRoot" }
if ([string]::IsNullOrWhiteSpace($OutDir)) { $OutDir = Join-Path $WorkRoot "native" }
if ($Jobs -le 0) { $Jobs = [Math]::Max(1, [Environment]::ProcessorCount - 1) }

$DlDir   = Join-Path $WorkRoot "dl"
$XDir    = Join-Path $WorkRoot "x"
$SrcRoot = Join-Path $WorkRoot "src"
$SdkRoot = Join-Path $WorkRoot "android-sdk"
New-Item -ItemType Directory -Force -Path $DlDir, $XDir, $SrcRoot, $SdkRoot, $OutDir | Out-Null

# NDK revision (as in Godot's platform/android/detect.py) -> download name.
$NdkNames = @{
  "27.2.12479018" = "r27c"
  "28.1.13356709" = "r28b"
  "28.2.13676358" = "r28c"
}

function Get-File($url, $dest) {
  if (Test-Path $dest) { Ok "already downloaded: $(Split-Path -Leaf $dest)"; return }
  Write-Host "   downloading $url"
  $tmp = "$dest.part"
  curl.exe -L --fail -sS -o $tmp $url
  if ($LASTEXITCODE -ne 0) { if (Test-Path $tmp) { Remove-Item $tmp }; throw "download failed ($LASTEXITCODE): $url" }
  Move-Item $tmp $dest
  Ok ("{0} ({1:N1} MB)" -f (Split-Path -Leaf $dest), ((Get-Item $dest).Length / 1MB))
}

function Expand-Fresh($zip, $dir) {
  if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
  New-Item -ItemType Directory -Force -Path $dir | Out-Null
  tar.exe -xf $zip -C $dir
  if ($LASTEXITCODE -ne 0) { throw "extract failed: $zip" }
}

function Assert-SameFile($steamFile, $pkgDir, $what) {
  $name = Split-Path -Leaf $steamFile
  if (-not (Test-Path $steamFile)) { throw "$name not found in the Steam install ($SteamDir)" }
  $pkg = Get-ChildItem $pkgDir -Recurse -Filter $name | Select-Object -First 1
  if (-not $pkg) { throw "$what package has no $name" }
  if ((Get-FileHash $steamFile).Hash -ne (Get-FileHash $pkg.FullName).Hash) {
    throw "$what package's $name differs from the game's. The game uses a different $what release; pass another version."
  }
  Ok "$name is byte-identical to the game's"
}

function Find-One($dir, $name) {
  $f = Get-ChildItem $dir -Recurse -Filter $name | Select-Object -First 1
  if (-not $f) { throw "$name not found under $dir" }
  return $f.FullName
}

if (-not (Test-Path (Join-Path $SteamDir "SlayTheSpire2.pck"))) { throw "Slay the Spire 2 not found at $SteamDir" }

# --- 1. Tools ---------------------------------------------------------------
Say "Checking Python and SCons"
python --version
if ($LASTEXITCODE -ne 0) { throw "Python 3 is required" }
python -m SCons --version *> $null
if ($LASTEXITCODE -ne 0) {
  python -m pip install --user scons
  if ($LASTEXITCODE -ne 0) { throw "pip install scons failed" }
}
Ok "SCons available"

# --- 2. Godot source + matching NDK -----------------------------------------
Say "Godot $GodotVersion-stable source"
$GodotTag = "$GodotVersion-stable"
$GodotZip = Join-Path $DlDir "godot-$GodotTag.zip"
Get-File "https://github.com/godotengine/godot/archive/refs/tags/$GodotTag.zip" $GodotZip
$GodotSrc = Join-Path $SrcRoot "godot-$GodotTag"
if (-not (Test-Path (Join-Path $GodotSrc "SConstruct"))) {
  tar.exe -xf $GodotZip -C $SrcRoot
  if ($LASTEXITCODE -ne 0) { throw "extract failed: $GodotZip" }
}
Ok $GodotSrc

$Detect = Get-Content (Join-Path $GodotSrc "platform\android\detect.py") -Raw
if ($Detect -notmatch 'def get_ndk_version\(\):\s*return "([0-9.]+)"') { throw "Could not read the NDK version from detect.py" }
$NdkRev = $Matches[1]
$NdkHome = Join-Path $SdkRoot "ndk\$NdkRev"
Say "Android NDK $NdkRev"
if (-not (Test-Path (Join-Path $NdkHome "source.properties"))) {
  $NdkName = $NdkNames[$NdkRev]
  if (-not $NdkName) { throw "Unknown NDK revision ${NdkRev}: add its rXX name to `$NdkNames, or unpack it to $NdkHome yourself" }
  $NdkZip = Join-Path $DlDir "android-ndk-$NdkName-windows.zip"
  Get-File "https://dl.google.com/android/repository/android-ndk-$NdkName-windows.zip" $NdkZip
  $tmp = Join-Path $SdkRoot "ndk\_unpack"
  Expand-Fresh $NdkZip $tmp
  $inner = Get-ChildItem $tmp -Directory | Select-Object -First 1
  Move-Item $inner.FullName $NdkHome
  Remove-Item $tmp -Recurse -Force
}
Ok $NdkHome

# --- 2b. Engine source edits -----------------------------------------------------
# One edit, in modules/mono: on Android, load the NativeAOT library when the pack
# has no .NET assemblies directory (the game's pack never does). Without it the
# stock engine stops at ".NET: Assemblies not found" and the game boots to a
# black screen. Details in tools/apply_engine_patches.py.
Say "Applying engine source edits"
python (Join-Path $Repo "tools\apply_engine_patches.py") $GodotSrc
if ($LASTEXITCODE -ne 0) { throw "engine source edits failed" }

# --- 3. Engine ----------------------------------------------------------------
Say "Building libgodot_android.so (this is the long step)"
# SCons links bin\libgodot.android.template_release.arm64.so, then MOVES it here:
$EngineOut = Join-Path $GodotSrc "platform\android\java\lib\libs\release\arm64-v8a\libgodot_android.so"
$env:ANDROID_HOME = $SdkRoot   # detect.py's can_build() reads the environment, not the SCons argument
Push-Location $GodotSrc
try {
  python -m SCons platform=android target=template_release arch=arm64 module_mono_enabled=yes `
    production=yes swappy=no "-j$Jobs"
  if ($LASTEXITCODE -ne 0) { throw "SCons failed with exit code $LASTEXITCODE" }
} finally { Pop-Location }
if (-not (Test-Path $EngineOut)) { $EngineOut = Find-One (Join-Path $GodotSrc "bin") "libgodot.android.template_release.arm64*.so" }
$EngineText = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($EngineOut))
if (-not $EngineText.Contains("$GodotVersion.stable.mono")) { throw "$EngineOut is not a $GodotVersion.stable mono build" }
if (-not $EngineText.Contains("godot_plugins_initialize")) { throw "$EngineOut lacks the .NET (NativeAOT) loader" }
if (-not $EngineText.Contains("no NativeAOT library could be loaded")) { throw "$EngineOut was built without tools\apply_engine_patches.py's edit" }
Copy-Item $EngineOut (Join-Path $OutDir "libgodot_android.so") -Force
Ok ("libgodot_android.so ({0:N1} MB, {1}.stable.mono)" -f ((Get-Item $EngineOut).Length / 1MB), $GodotVersion)

$CxxShared = Join-Path $NdkHome "toolchains\llvm\prebuilt\windows-x86_64\sysroot\usr\lib\aarch64-linux-android\libc++_shared.so"
if (-not (Test-Path $CxxShared)) { throw "libc++_shared.so not found in the NDK at $CxxShared" }
Copy-Item $CxxShared (Join-Path $OutDir "libc++_shared.so") -Force
Ok "libc++_shared.so (NDK $NdkRev)"

# --- 4. FMOD --------------------------------------------------------------------
Say "fmod-gdextension $FmodRelease"
$FmodZip = Join-Path $DlDir "fmod-gdextension-$FmodRelease-addons.zip"
Get-File "https://github.com/utopia-rise/fmod-gdextension/releases/download/$FmodRelease/addons.zip" $FmodZip
$FmodX = Join-Path $XDir "fmod-$FmodRelease"
Expand-Fresh $FmodZip $FmodX
foreach ($n in "libGodotFmod.windows.template_release.x86_64.dll", "fmod.dll", "fmodstudio.dll") {
  Assert-SameFile (Join-Path $SteamDir $n) $FmodX "fmod-gdextension"
}
$FmodArm = Split-Path -Parent (Find-One $FmodX "libGodotFmod.android.template_release.arm64.so")
foreach ($n in "libGodotFmod.android.template_release.arm64.so", "libfmod.so", "libfmodstudio.so") {
  $src = Join-Path $FmodArm $n
  if (-not (Test-Path $src)) { throw "$n missing from the fmod-gdextension package" }
  Copy-Item $src (Join-Path $OutDir $n) -Force
  Ok $n
}

# --- 5. Spine ---------------------------------------------------------------------
Say "spine-godot $SpineVersion GDExtension for Godot $GodotTag"
$SpineZip = Join-Path $DlDir "spine-godot-extension-$SpineVersion-$GodotTag.zip"
Get-File "https://spine-godot.s3.eu-central-1.amazonaws.com/$SpineVersion/$GodotTag/spine-godot-extension-$SpineVersion-$GodotTag.zip" $SpineZip
$SpineX = Join-Path $XDir "spine-$SpineVersion-$GodotTag"
Expand-Fresh $SpineZip $SpineX
Assert-SameFile (Join-Path $SteamDir "libspine_godot.windows.template_release.x86_64.dll") $SpineX "spine-godot"
Copy-Item (Find-One $SpineX "libspine_godot.android.template_release.arm64.so") (Join-Path $OutDir "libspine_godot.android.template_release.arm64.so") -Force
Ok "libspine_godot.android.template_release.arm64.so"

# --- 6. Manifest --------------------------------------------------------------------
Say "Writing manifest"
$Manifest = @(
  "Native libraries for sts2_nx, built from official sources by scripts/build-native-from-source.ps1",
  "Godot engine   : $GodotTag (stock source + tools\apply_engine_patches.py, android template_release arm64, mono, no Swappy), NDK $NdkRev",
  "fmod-gdextension: $FmodRelease (Windows binaries identical to the game's)",
  "spine-godot    : $SpineVersion for $GodotTag (Windows binary identical to the game's)",
  ""
)
foreach ($f in Get-ChildItem $OutDir -Filter *.so | Sort-Object Name) {
  $Manifest += "{0}  {1,10}  {2}" -f (Get-FileHash $f.FullName).Hash, $f.Length, $f.Name
}
[System.IO.File]::WriteAllLines((Join-Path $OutDir "MANIFEST.txt"), $Manifest, [System.Text.UTF8Encoding]::new($false))
$Manifest | ForEach-Object { Write-Host "   $_" }

Say "Done. Next: scripts\build-windows-native.ps1 -NativeDir `"$OutDir`""
