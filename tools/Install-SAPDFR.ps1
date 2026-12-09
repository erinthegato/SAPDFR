<#
  Install-SAPDFR.ps1 -- one-click update of SAPDFR on your PS Vita over FTP

  What it does:
    1. Downloads the newest GTASA.vpk from the "nightly" release of
       erinthegato/SAPDFR (or uses a GTASA.vpk you give it with -Vpk).
    2. Takes eboot.bin, companion.bin and controls.txt out of the VPK.
    3. Uploads them straight into ux0:app/GTASA0000/ on the Vita, so you do
       not have to install the VPK in VitaShell again.
       If GTA: SA is not installed yet, it uploads the whole VPK to
       ux0:downloads/ instead, for you to install once in VitaShell.

  Before running: open VitaShell on the Vita and press SELECT to start FTP.

  First run asks for:
    - the Vita's IP address (shown on the VitaShell FTP screen)
    - a GitHub token, because the repo is private
      (github.com -> Settings -> Developer settings -> Fine-grained tokens,
       access to erinthegato/SAPDFR, "Contents: Read-only")
  Both are saved in %APPDATA%\SAPDFR\settings.json for next time.
  If the GitHub CLI (gh) is installed and logged in, no token is needed.

  Options:
    -Vpk <path>   use this VPK instead of downloading
    -Ip <address> use this Vita IP (and remember it)
    -Reset        forget the saved IP and token
#>
param(
  [string]$Vpk = "",
  [string]$Ip = "",
  [switch]$Reset
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.IO.Compression.FileSystem

$Repo      = "erinthegato/SAPDFR"
$Tag       = "nightly"
$TitleId   = "GTASA0000"
$FtpPort   = 1337
$AppFiles  = @("eboot.bin", "companion.bin", "controls.txt")

$SettingsDir  = Join-Path $env:APPDATA "SAPDFR"
$SettingsFile = Join-Path $SettingsDir "settings.json"
$WorkDir      = Join-Path $env:TEMP "SAPDFR-install"

function Say($text, $color = "Gray") { Write-Host $text -ForegroundColor $color }

# ---------- settings ----------
if ($Reset -and (Test-Path $SettingsFile)) { Remove-Item $SettingsFile }
$settings = @{ ip = ""; token = "" }
if (Test-Path $SettingsFile) {
  $saved = Get-Content $SettingsFile -Raw | ConvertFrom-Json
  if ($saved.ip)    { $settings.ip = $saved.ip }
  if ($saved.token) { $settings.token = $saved.token }
}
function Save-Settings {
  New-Item -ItemType Directory -Force -Path $SettingsDir | Out-Null
  ($settings | ConvertTo-Json) | Set-Content -Path $SettingsFile -Encoding UTF8
}

if ($Ip) { $settings.ip = $Ip }
if (-not $settings.ip) {
  $settings.ip = Read-Host "Vita IP address (from the VitaShell FTP screen, e.g. 192.168.3.92)"
}
$settings.ip = ($settings.ip -replace '^ftp://', '' -replace ':\d+$', '' -replace '/.*$', '').Trim()
Save-Settings

New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null

# ---------- 1. get the VPK ----------
if ($Vpk) {
  if (-not (Test-Path $Vpk)) { throw "VPK not found: $Vpk" }
  $VpkPath = (Resolve-Path $Vpk).Path
  Say "Using local VPK: $VpkPath"
} else {
  $VpkPath = Join-Path $WorkDir "GTASA.vpk"
  if (Test-Path $VpkPath) { Remove-Item $VpkPath }
  $gh = Get-Command gh -ErrorAction SilentlyContinue
  $downloaded = $false
  if ($gh) {
    Say "Downloading latest SAPDFR build with GitHub CLI..."
    try {
      $ErrorActionPreference = "Continue"
      & gh release download $Tag -R $Repo -p "GTASA.vpk" -D $WorkDir --clobber 2>&1 | Out-Null
      $downloaded = ($LASTEXITCODE -eq 0) -and (Test-Path $VpkPath)
    } catch {
      $downloaded = $false
    } finally {
      $ErrorActionPreference = "Stop"
    }
  }
  if (-not $downloaded) {
    if (-not $settings.token) {
      Say "The SAPDFR repo is private, so a GitHub token is needed (read-only is enough)." "Yellow"
      $secure = Read-Host "Paste your GitHub token" -AsSecureString
      $settings.token = [Runtime.InteropServices.Marshal]::PtrToStringAuto(
        [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure))
      Save-Settings
    }
    Say "Downloading latest SAPDFR build..."
    $headers = @{ Authorization = "Bearer $($settings.token)"; "User-Agent" = "SAPDFR-installer" }
    try {
      $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/tags/$Tag" -Headers $headers
    } catch {
      $settings.token = ""; Save-Settings
      throw "GitHub refused the token (it was cleared, run again to enter a new one). $_"
    }
    $asset = $release.assets | Where-Object { $_.name -eq "GTASA.vpk" } | Select-Object -First 1
    if (-not $asset) { throw "No GTASA.vpk in the $Tag release." }
    # GitHub answers with a redirect to its file storage. Windows PowerShell 5.1
    # would send the token there too, which that server rejects, so follow the
    # redirect ourselves without the token.
    $req = [Net.HttpWebRequest]::Create($asset.url)
    $req.Headers.Add("Authorization", "Bearer $($settings.token)")
    $req.UserAgent = "SAPDFR-installer"
    $req.Accept = "application/octet-stream"
    $req.AllowAutoRedirect = $false
    $resp = $req.GetResponse()
    $location = $resp.Headers["Location"]
    $resp.Close()
    if (-not $location) { throw "GitHub did not return a download link." }
    Invoke-WebRequest -Uri $location -OutFile $VpkPath -UseBasicParsing -UserAgent "SAPDFR-installer"
    Say ("Build from {0}" -f ([DateTime]$asset.updated_at).ToLocalTime())
  }
  Say ("Downloaded GTASA.vpk ({0:N1} MB)" -f ((Get-Item $VpkPath).Length / 1MB)) "Green"
}

# ---------- 2. unpack ----------
$Extract = Join-Path $WorkDir "vpk"
if (Test-Path $Extract) { Remove-Item $Extract -Recurse -Force }
[IO.Compression.ZipFile]::ExtractToDirectory($VpkPath, $Extract)
foreach ($f in $AppFiles) {
  if (-not (Test-Path (Join-Path $Extract $f))) { throw "The VPK is missing $f" }
}

# ---------- 3. FTP helpers ----------
$FtpBase = "ftp://$($settings.ip):$FtpPort"
function New-Ftp($path, $method) {
  $req = [Net.FtpWebRequest]::Create("$FtpBase$path")
  $req.Method = $method
  $req.Credentials = New-Object Net.NetworkCredential("anonymous", "")
  $req.UsePassive = $true
  $req.UseBinary = $true
  $req.KeepAlive = $false
  $req.Timeout = 15000
  return $req
}
function Ftp-List($path) {
  # LIST (not NLST): every VitaShell version supports it.
  $resp = (New-Ftp $path ([Net.WebRequestMethods+Ftp]::ListDirectoryDetails)).GetResponse()
  $reader = New-Object IO.StreamReader($resp.GetResponseStream())
  $list = $reader.ReadToEnd() -split "`r?`n" | Where-Object { $_ }
  $reader.Close(); $resp.Close()
  return $list
}
function Ftp-Upload($localFile, $remotePath) {
  $bytes = [IO.File]::ReadAllBytes($localFile)
  $req = New-Ftp $remotePath ([Net.WebRequestMethods+Ftp]::UploadFile)
  $req.ContentLength = $bytes.Length
  $stream = $req.GetRequestStream()
  $stream.Write($bytes, 0, $bytes.Length)
  $stream.Close()
  ($req.GetResponse()).Close()
  Say ("  uploaded {0} ({1:N0} KB)" -f $remotePath, ($bytes.Length / 1KB)) "Green"
}

Say "Connecting to the Vita at $($settings.ip):$FtpPort..."
try {
  $appList = Ftp-List "/ux0:/app/"
} catch {
  throw "Could not reach the Vita over FTP. Is VitaShell showing the FTP screen (press SELECT), and is the PC on the same Wi-Fi? ($_)"
}
$installed = $appList | Where-Object { $_.Trim() -match "(^|\s|/)$TitleId$" }

# ---------- 4. install ----------
if ($installed) {
  Say "GTA: SA is installed: updating it in place."
  foreach ($f in $AppFiles) {
    Ftp-Upload (Join-Path $Extract $f) "/ux0:/app/$TitleId/$f"
  }
  Say ""
  Say "Done! Close VitaShell's FTP screen and start GTA: SA." "Green"
} else {
  Say "GTA: SA is not installed yet: uploading the VPK to ux0:downloads/." "Yellow"
  Ftp-Upload $VpkPath "/ux0:/downloads/GTASA.vpk"
  Say ""
  Say "Done! In VitaShell open ux0:downloads/, press X on GTASA.vpk to install it." "Green"
  Say "Next time this script will update the game directly."
}
