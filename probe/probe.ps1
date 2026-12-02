# djay Pro on a GitHub Windows runner: find its installer, install it, start it, and record what it does.
# Everything lands in .\out (uploaded as the run's artifact): the download page and its links, what the installer is,
# where djay installed, what it wrote (settings files and registry), screenshots while it runs, its UI Automation
# tree (to find its settings, e.g. OSC), and every OSC packet sent to the usual ports meanwhile.

$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'
$out = Join-Path $PWD 'out'
New-Item -ItemType Directory -Force $out | Out-Null
function Note([string]$text) { Write-Host $text; Add-Content (Join-Path $out 'notes.txt') $text }

Add-Type -AssemblyName System.Windows.Forms, System.Drawing
function Shot([string]$name) {
    $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
    $bmp.Save((Join-Path $out "$name.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
}
function Listing([string]$name) {
    $roots = @($env:LOCALAPPDATA, $env:APPDATA, "$env:USERPROFILE\Documents", "$env:USERPROFILE\Music", $env:ProgramData)
    Get-ChildItem $roots -Recurse -Depth 3 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName | Sort-Object |
        Set-Content (Join-Path $out "files-$name.txt")
    & reg.exe export HKCU\Software (Join-Path $out "hkcu-$name.reg") /y | Out-Null
}

# 1. The download page and its links
$headers = @{ 'User-Agent' = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126 Safari/537.36' }
$pages = 'https://www.algoriddim.com/djay-pro-windows', 'https://www.algoriddim.com/djay-pro-windows/download'
$links = @()
foreach ($page in $pages) {
    try {
        $r = Invoke-WebRequest -Uri $page -Headers $headers -UseBasicParsing -MaximumRedirection 5
        $file = Join-Path $out ('page-' + ($page -replace '[^a-z0-9]+', '-') + '.html')
        Set-Content $file $r.Content
        $links += ([regex]::Matches($r.Content, 'href="([^"]+)"') | ForEach-Object { $_.Groups[1].Value })
        Note "page $page : $($r.StatusCode), $($r.Content.Length) bytes"
    } catch { Note "page $page : $($_.Exception.Message)" }
}
$links = $links | Sort-Object -Unique
$links | Set-Content (Join-Path $out 'links.txt')
# Into the log as well (the artifact can't always be read): the links that could lead to the download, and the small
# download page itself.
$links | Where-Object { $_ -match 'download|windows|win|\.exe|msix|store|microsoft|cdn|installer|setup' } | ForEach-Object { Write-Host "link: $_" }
$small = Get-ChildItem $out -Filter 'page-*download*.html' -ErrorAction SilentlyContinue | Select-Object -First 1
if ($small) { Write-Host '--- download page ---'; Get-Content $small.FullName | Select-Object -First 200 | ForEach-Object { Write-Host $_ }; Write-Host '--- end ---' }
foreach ($page in Get-ChildItem $out -Filter 'page-*.html') {
    $content = Get-Content $page.FullName -Raw
    foreach ($m in [regex]::Matches($content, '(https?:)?//[^"''\s<>]+\.(exe|msix|msixbundle|appinstaller|zip)[^"''\s<>]*')) { Write-Host "file url: $($m.Value)" }
    foreach ($m in [regex]::Matches($content, '[^"''\s<>]*(ms-windows-store|apps\.microsoft\.com|9P9RB7ZF49XK|9NBLGGH4VM4H)[^"''\s<>]*')) { Write-Host "store url: $($m.Value)" }
}
$candidates = @($links | Where-Object { $_ -match '\.(exe|msix|msixbundle|appx|appxbundle|appinstaller)(\?|$)' -or $_ -match 'download' -and $_ -match 'windows|win' })
Note "installer candidates: $($candidates -join ' | ')"

# The download is a short link: followed hop by hop. A Microsoft Store product id at the end is installed with winget.
$storeId = $null
$hop = 'https://geni.us/djayProWindows'
for ($i = 0; $i -lt 8 -and $hop; $i++) {
    try {
        $req = [Net.HttpWebRequest]::Create($hop)
        $req.AllowAutoRedirect = $false
        $req.UserAgent = $headers['User-Agent']
        $resp = $req.GetResponse()
    } catch [Net.WebException] { $resp = $_.Exception.Response }
    if (-not $resp) { Note "hop $hop : no answer"; break }
    $next = $resp.Headers['Location']
    Note "hop $hop : $([int]$resp.StatusCode) -> $next"
    if (-not $next) {
        $body = (New-Object IO.StreamReader($resp.GetResponseStream())).ReadToEnd()
        $m = [regex]::Match($body, '(https?://[^"''\s<>]*(microsoft|ms-windows-store)[^"''\s<>]*)')
        $next = if ($m.Success) { $m.Groups[1].Value } else { $null }
        if ($next) { Note "  in its page: $next" }
    }
    $resp.Close()
    if ($next -and $next -notlike 'http*') { $next = ([Uri]::new([Uri]$hop, $next)).AbsoluteUri }
    $hop = $next
    if ($hop -match '(9[A-Z0-9]{11})') { $storeId = $Matches[1].ToUpper() }
}
# The ids search results show for djay on the Microsoft Store, each described by winget.
& winget --version | ForEach-Object { Note "winget $_" }
foreach ($id in @($storeId, '9P9RB7ZF49XK', '9NBLGGH4VM4H') | Where-Object { $_ } | Select-Object -Unique) {
    $show = & winget show --id $id --source msstore --accept-source-agreements 2>&1 | Select-Object -First 12
    $show | ForEach-Object { Note "winget show ${id}: $_" }
    if (-not $storeId -and ($show -match 'djay')) { $storeId = $id }
}
Note "Microsoft Store id: $storeId"
if ($storeId) {
    Listing 'before'
    & winget --version | ForEach-Object { Note "winget $_" }
    $w = & winget install --id $storeId --source msstore --accept-package-agreements --accept-source-agreements --silent 2>&1
    $w | ForEach-Object { Note "winget: $_" }
}

# 2. Download the first real installer
$installer = $null
foreach ($c in $candidates) {
    $url = if ($c -like 'http*') { $c } else { 'https://www.algoriddim.com' + $c }
    try {
        $resp = Invoke-WebRequest -Uri $url -Headers $headers -UseBasicParsing -MaximumRedirection 10 -OutFile (Join-Path $env:RUNNER_TEMP 'djay-download') -PassThru
        $ct = $resp.Headers['Content-Type']
        $size = (Get-Item (Join-Path $env:RUNNER_TEMP 'djay-download')).Length
        Note "download $url : $ct, $size bytes"
        if ($size -gt 5MB) {
            $bytes = [IO.File]::ReadAllBytes((Join-Path $env:RUNNER_TEMP 'djay-download'))
            $ext = if ($bytes[0] -eq 0x4D -and $bytes[1] -eq 0x5A) { '.exe' } elseif ($bytes[0] -eq 0x50 -and $bytes[1] -eq 0x4B) { '.msix' } else { '.bin' }
            $installer = Join-Path $env:RUNNER_TEMP ('djay-installer' + $ext)
            Move-Item (Join-Path $env:RUNNER_TEMP 'djay-download') $installer -Force
            break
        }
    } catch { Note "download $url : $($_.Exception.Message)" }
}
$fromStore = [bool](Get-AppxPackage *djay* -ErrorAction SilentlyContinue)
if (-not $installer -and -not $fromStore) { Note 'NO INSTALLER FOUND'; Shot 'no-installer'; exit 0 }
if ($installer) {
$sig = Get-AuthenticodeSignature $installer
Note "installer $installer : signature $($sig.Status) by $($sig.SignerCertificate.Subject)"
$text = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($installer)[0..([Math]::Min(20MB, (Get-Item $installer).Length) - 1)])
foreach ($kind in 'Nullsoft', 'Inno Setup', 'WiX', 'Squirrel', 'InstallShield', 'Advanced Installer', 'MSIX', 'AppxManifest', 'Electron', 'Qt5Core', 'Qt6Core') {
    if ($text.Contains($kind)) { Note "installer mentions: $kind" }
}

}
# 3. Install
if (-not $fromStore) { Listing 'before' }
if (-not $installer) { Note 'installed from the Microsoft Store' }
elseif ($installer -like '*.msix') {
    try { Add-AppxPackage -Path $installer -ErrorAction Stop; Note 'Add-AppxPackage: ok' } catch { Note "Add-AppxPackage: $($_.Exception.Message)" }
} else {
    $installArgs = if ($text.Contains('Inno Setup')) { '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART' } elseif ($text.Contains('Nullsoft')) { '/S' } else { '/quiet /norestart' }
    $p = Start-Process $installer -ArgumentList $installArgs -PassThru
    if (-not $p.WaitForExit(600000)) { Note 'installer still running after 10 min'; Shot 'installer-stuck' }
    Note "installer ($installArgs) exit $($p.ExitCode)"
}
Start-Sleep 10
Shot 'after-install'

# 4. Where djay is
$appx = Get-AppxPackage *djay* -ErrorAction SilentlyContinue
if ($appx) { Note "appx: $($appx.Name) $($appx.Version) $($appx.InstallLocation)" }
$exe = @(Get-ChildItem "$env:ProgramFiles", "${env:ProgramFiles(x86)}", "$env:LOCALAPPDATA" -Recurse -Depth 4 -Filter '*djay*.exe' -ErrorAction SilentlyContinue |
         Where-Object { $_.Name -notmatch 'unins|setup|install|update' }) | Select-Object -First 1
Note "exe: $($exe.FullName)"
Get-StartApps | Where-Object { $_.Name -match 'djay' } | ForEach-Object { Note "start app: $($_.Name) -> $($_.AppID)" }

# 5. Start it, with the OSC listener running, screenshots and the UI tree as it comes up
$listener = Start-Process python -ArgumentList @("$PSScriptRoot\osc_listen.py", (Join-Path $out 'osc.jsonl'), '170') -PassThru -RedirectStandardOutput (Join-Path $out 'osc-listener.txt') -NoNewWindow
$app = Get-StartApps | Where-Object { $_.Name -match 'djay' } | Select-Object -First 1
if ($exe) { Start-Process $exe.FullName } elseif ($app) { Start-Process "shell:AppsFolder\$($app.AppID)" } else { Note 'nothing to start' }
for ($i = 1; $i -le 15; $i++) { Start-Sleep 10; Shot ('running-{0:d2}' -f $i) }
Get-Process | Where-Object { $_.ProcessName -match 'djay' } | ForEach-Object { Note "process: $($_.ProcessName) $($_.Path) window '$($_.MainWindowTitle)'" }

# The UI Automation tree of djay's window (names, control types): where its settings and OSC switch are
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$djay = Get-Process | Where-Object { $_.ProcessName -match 'djay' -and $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if ($djay) {
    $root = [System.Windows.Automation.AutomationElement]::FromHandle($djay.MainWindowHandle)
    $all = $root.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)
    $lines = foreach ($e in $all) { try { '{0} | {1} | {2}' -f $e.Current.ControlType.ProgrammaticName, $e.Current.Name, $e.Current.AutomationId } catch { } }
    $lines | Set-Content (Join-Path $out 'uia-tree.txt')
    Note "UI Automation: $($all.Count) elements"
}

# 6. What it wrote
$listener.WaitForExit(60000) | Out-Null
Listing 'after'
$before = Get-Content (Join-Path $out 'files-before.txt'); $after = Get-Content (Join-Path $out 'files-after.txt')
$new = Compare-Object $before $after | Where-Object SideIndicator -eq '=>' | Select-Object -ExpandProperty InputObject
$new | Set-Content (Join-Path $out 'files-new.txt')
$keep = Join-Path $out 'settings'
New-Item -ItemType Directory -Force $keep | Out-Null
foreach ($f in $new) {
    $item = Get-Item $f -ErrorAction SilentlyContinue
    if ($item -and -not $item.PSIsContainer -and $item.Length -lt 2MB -and $item.Extension -match '\.(json|plist|xml|ini|cfg|txt|log|db|sqlite|settings|dat)$') {
        Copy-Item $f (Join-Path $keep (($f -replace '[:\\]+', '_'))) -ErrorAction SilentlyContinue
    }
}
Note "new files: $($new.Count)"
Note 'probe finished'
