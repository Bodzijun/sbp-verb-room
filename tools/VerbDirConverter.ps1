# Verb Room - minimal window for verbdir_tool.exe (SOFA / CSV -> .verbdir).
# Start it with "VerbDir Converter.cmd" next to this file.
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$tool = @((Join-Path $here 'verbdir_tool.exe'), (Join-Path $here 'bin\verbdir_tool.exe'),
          (Join-Path $here '..\verbdir_tool.exe'), (Join-Path $here '..\build-msvc\verbdir_tool.exe')) |
    Where-Object { Test-Path $_ } | Select-Object -First 1

$form = New-Object System.Windows.Forms.Form
$form.Text = 'Verb Room - directivity converter'
$form.ClientSize = New-Object System.Drawing.Size(640, 560)
$form.StartPosition = 'CenterScreen'
$form.Font = New-Object System.Drawing.Font('Segoe UI', 9)
$form.AllowDrop = $true

$y = 12
function Add-Label($text) {
    $l = New-Object System.Windows.Forms.Label
    $l.Text = $text; $l.Location = New-Object System.Drawing.Point(12, ($script:y + 3)); $l.Size = New-Object System.Drawing.Size(110, 20)
    $form.Controls.Add($l)
}
function Add-Text($text, $width = 400) {
    $t = New-Object System.Windows.Forms.TextBox
    $t.Text = $text; $t.Location = New-Object System.Drawing.Point(126, $script:y); $t.Size = New-Object System.Drawing.Size($width, 23)
    $form.Controls.Add($t); $script:y += 30; return $t
}

Add-Label 'Input'
$inBox = Add-Text '' 310
$browse = New-Object System.Windows.Forms.Button
$browse.Text = 'File...'; $browse.Location = New-Object System.Drawing.Point(444, ($y - 31)); $browse.Size = New-Object System.Drawing.Size(86, 25)
$form.Controls.Add($browse)
$browseDir = New-Object System.Windows.Forms.Button
$browseDir.Text = 'Folder...'; $browseDir.Location = New-Object System.Drawing.Point(536, ($y - 31)); $browseDir.Size = New-Object System.Drawing.Size(90, 25)
$form.Controls.Add($browseDir)

Add-Label 'Profile name';  $nameBox = Add-Text ''
Add-Label 'Category';      $catBox = Add-Text 'Custom'
Add-Label 'Licence';       $licBox = Add-Text 'Personal use'
Add-Label 'Attribution';   $attBox = Add-Text '' 500
Add-Label 'Output';        $outBox = Add-Text '' 500

Add-Label 'Detail (order)'
$order = New-Object System.Windows.Forms.NumericUpDown
$order.Minimum = 0; $order.Maximum = 8; $order.Value = 4
$order.Location = New-Object System.Drawing.Point(126, $y); $order.Size = New-Object System.Drawing.Size(50, 23)
$form.Controls.Add($order)
$cut = New-Object System.Windows.Forms.Label
$cut.Text = 'Chamber cutoff, Hz (0 = none)'; $cut.Location = New-Object System.Drawing.Point(200, ($y + 3)); $cut.Size = New-Object System.Drawing.Size(180, 20)
$form.Controls.Add($cut)
$cutBox = New-Object System.Windows.Forms.TextBox
$cutBox.Text = '0'; $cutBox.Location = New-Object System.Drawing.Point(384, $y); $cutBox.Size = New-Object System.Drawing.Size(60, 23)
$form.Controls.Add($cutBox)
$y += 30

$dbCheck = New-Object System.Windows.Forms.CheckBox
$dbCheck.Text = 'CSV values are in dB'; $dbCheck.Location = New-Object System.Drawing.Point(126, $y); $dbCheck.Size = New-Object System.Drawing.Size(170, 22)
$form.Controls.Add($dbCheck)
$cwCheck = New-Object System.Windows.Forms.CheckBox
$cwCheck.Text = 'Azimuth increases clockwise'; $cwCheck.Location = New-Object System.Drawing.Point(300, $y); $cwCheck.Size = New-Object System.Drawing.Size(220, 22)
$form.Controls.Add($cwCheck)
$y += 30

$convert = New-Object System.Windows.Forms.Button
$convert.Text = 'Convert'; $convert.Location = New-Object System.Drawing.Point(126, $y); $convert.Size = New-Object System.Drawing.Size(120, 30)
$form.Controls.Add($convert)
$check = New-Object System.Windows.Forms.Button
$check.Text = 'Check a .verbdir...'; $check.Location = New-Object System.Drawing.Point(256, $y); $check.Size = New-Object System.Drawing.Size(140, 30)
$form.Controls.Add($check)
$setup = New-Object System.Windows.Forms.Button
$setup.Text = 'Set up SOFA support'; $setup.Location = New-Object System.Drawing.Point(406, $y); $setup.Size = New-Object System.Drawing.Size(150, 30)
$form.Controls.Add($setup)
$y += 40

$log = New-Object System.Windows.Forms.TextBox
$log.Multiline = $true; $log.ReadOnly = $true; $log.ScrollBars = 'Both'; $log.WordWrap = $false
$log.Font = New-Object System.Drawing.Font('Consolas', 9)
$log.Location = New-Object System.Drawing.Point(12, $y); $log.Size = New-Object System.Drawing.Size(616, (560 - $y - 12))
$log.Anchor = 'Top,Bottom,Left,Right'
$form.Controls.Add($log)

if ($tool) { $log.Text = "Converter: $tool`r`nDrop a .sofa or .csv file here, or a folder to convert every file in it.`r`n.csv files need nothing else. .sofa files need Python 3 with the numpy and h5py packages: press 'Set up SOFA support' once and follow the messages.`r`n" }
else {
    $log.Text = "verbdir_tool.exe was not found.`r`n`r`nIt must be in the same folder as this script. The Windows download (Ko-fi) contains it in its 'tools' folder, so run the converter from there. If you copied only the script from GitHub, copy the whole 'tools' folder from the download, or build verbdir_tool from the source.`r`n"
    $convert.Enabled = $false; $check.Enabled = $false; $setup.Enabled = $false
}

# SOFA extraction is done by tools\sofa_to_verbdir.py, which needs Python 3 + numpy + h5py. Find a working Python
# (the 'python' command, or the Windows 'py' launcher) and tell the user exactly what is missing.
# Python candidates, best first. The newest Python often has no prebuilt h5py yet (pip then tries to build it and fails),
# so older versions found through the 'py' launcher are preferred. A Python that already has numpy + h5py always wins.
function Get-PythonCandidates {
    $list = New-Object System.Collections.ArrayList
    if ($env:VERBDIR_PYTHON) { [void]$list.Add($env:VERBDIR_PYTHON) }
    foreach ($ver in @('3.13', '3.12', '3.11', '3.10')) {
        try {
            $exe = & py "-$ver" -c "import sys; print(sys.executable)" 2>$null
            if ($LASTEXITCODE -eq 0 -and $exe -and (Test-Path "$exe".Trim())) { [void]$list.Add("$exe".Trim()) }
        } catch { }
    }
    [void]$list.Add('python')
    try {
        $exe = & py -3 -c "import sys; print(sys.executable)" 2>$null
        if ($LASTEXITCODE -eq 0 -and $exe -and (Test-Path "$exe".Trim())) { [void]$list.Add("$exe".Trim()) }
    } catch { }
    return $list
}
function Get-PythonVersion($c) {
    try {
        $v = & $c -c "import sys; print('%d.%d' % sys.version_info[:2])" 2>$null
        if ($LASTEXITCODE -eq 0 -and "$v".Trim() -match '^3\.\d+$') { return "$v".Trim() }
    } catch { }
    return $null
}
function Find-Python {
    $usable = New-Object System.Collections.ArrayList
    foreach ($c in (Get-PythonCandidates)) {
        if (-not (Get-PythonVersion $c)) { continue }
        & $c -c "import numpy, h5py" 2>$null | Out-Null
        if ($LASTEXITCODE -eq 0) { return $c }
        [void]$usable.Add($c)
    }
    if ($usable.Count -gt 0) { return $usable[0] }
    return $null
}
function Test-SofaSupport($install) {
    $py = Find-Python
    if (-not $py) {
        $log.AppendText("`r`nPython 3 was not found. SOFA files need it (free, one-time install):`r`n  1. Download Python from https://www.python.org/downloads/`r`n  2. In the installer tick 'Add python.exe to PATH', then install.`r`n  3. Close this converter, start it again and press 'Set up SOFA support'.`r`n(.csv files work without Python.)`r`n")
        return $false
    }
    $env:VERBDIR_PYTHON = $py
    & $py -c "import numpy, h5py" 2>$null | Out-Null
    if ($LASTEXITCODE -eq 0) { $log.AppendText("`r`nSOFA support is ready (Python: $py).`r`n"); return $true }
    if (-not $install) {
        $log.AppendText("`r`nPython is installed ($py), but the numpy and h5py packages are missing. Press 'Set up SOFA support' to install them (needs internet, takes about a minute).`r`n")
        return $false
    }
    $form.Cursor = 'WaitCursor'; $log.AppendText("`r`nInstalling numpy and h5py for $py ...`r`n"); $form.Refresh()
    try {
        $out = & $py -m pip install --user --only-binary=:all: numpy h5py 2>&1 | Out-String
        $log.AppendText(($out -replace "(?<!`r)`n", "`r`n"))
    } catch { $log.AppendText("pip failed: $($_.Exception.Message)`r`n") }
    $form.Cursor = 'Default'
    & $py -c "import numpy, h5py" 2>$null | Out-Null
    if ($LASTEXITCODE -eq 0) { $log.AppendText("`r`nSOFA support is ready.`r`n"); return $true }
    $pyVer = Get-PythonVersion $py
    $log.AppendText("`r`nInstallation did not finish. Python $pyVer may be too new: prebuilt h5py packages for the newest Python are often not published yet.`r`nInstall Python 3.13 (or 3.12) from https://www.python.org/downloads/ next to it (tick 'Add python.exe to PATH' is not required), close this converter, start it again and press 'Set up SOFA support'. The converter picks Python 3.13 / 3.12 / 3.11 / 3.10 automatically through the Windows 'py' launcher.`r`nIf it is a different problem, open a Command Prompt and run:`r`n  python -m pip install numpy h5py`r`n")
    return $false
}

function Get-ProfileName($path) {
    $n = [System.IO.Path]::GetFileNameWithoutExtension($path) -replace '_(3rdOctave|singleTones|recordings)$', ''
    return (($n -replace '_', ' ') -replace '\s+', ' ').Trim()
}
function Set-Input($path) {
    $inBox.Text = $path
    if (Test-Path $path -PathType Container) {
        $n = @(Get-ChildItem -LiteralPath $path -File | Where-Object { $_.Extension -in '.sofa', '.csv' }).Count
        $nameBox.Text = ''; $nameBox.Enabled = $false
        $outBox.Text = Join-Path $path 'verbdir'
        $log.AppendText("Folder: $n file(s). Each becomes its own profile named after the file; output is a folder.`r`n")
        return
    }
    $nameBox.Enabled = $true
    $base = [System.IO.Path]::GetFileNameWithoutExtension($path)
    if (-not $nameBox.Text) { $nameBox.Text = $base }
    $outBox.Text = Join-Path ([System.IO.Path]::GetDirectoryName($path)) ($base + '.verbdir')
}
function Run-Tool($toolArgs) {
    $form.Cursor = 'WaitCursor'; $log.AppendText("`r`n> verbdir_tool $($toolArgs -join ' ')`r`n"); $form.Refresh()
    $ok = $false
    try {
        $out = & $tool @toolArgs 2>&1 | Out-String
        $log.AppendText(($out -replace "(?<!`r)`n", "`r`n"))
        $ok = ($LASTEXITCODE -eq 0)
        $log.AppendText($(if ($ok) { "DONE`r`n" } else { "FAILED (exit code $LASTEXITCODE)`r`n" }))
    } catch { $log.AppendText("FAILED: $($_.Exception.Message)`r`n") }
    $form.Cursor = 'Default'
    return $ok
}

$browse.Add_Click({
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Filter = 'Directivity data (*.sofa;*.csv)|*.sofa;*.csv|All files (*.*)|*.*'
    if ($d.ShowDialog() -eq 'OK') { Set-Input $d.FileName }
})
$browseDir.Add_Click({
    $d = New-Object System.Windows.Forms.FolderBrowserDialog
    $d.Description = 'Folder with .sofa or .csv files (each file becomes one profile)'
    if ($d.ShowDialog() -eq 'OK') { Set-Input $d.SelectedPath }
})
$form.Add_DragEnter({ if ($_.Data.GetDataPresent([System.Windows.Forms.DataFormats]::FileDrop)) { $_.Effect = 'Copy' } })
$form.Add_DragDrop({ $f = $_.Data.GetData([System.Windows.Forms.DataFormats]::FileDrop); if ($f) { Set-Input $f[0] } })

function Get-ToolArgs($in, $out, $name) {
    $id = ($name.ToLower() -replace '[^a-z0-9]+', '_').Trim('_')
    if (-not $id) { $id = 'custom_profile' }
    $kind = if ([System.IO.Path]::GetExtension($in).ToLower() -eq '.csv') { '--csv' } else { '--sofa' }
    $a = @($kind, $in, '-o', $out, '--id', $id, '--name', $name,
           '--order', [string][int]$order.Value, '--category', $catBox.Text.Trim(), '--license', $licBox.Text.Trim())
    if ($attBox.Text.Trim()) { $a += @('--attribution', $attBox.Text.Trim()) }
    if ($dbCheck.Checked) { $a += '--db' }
    if ($cwCheck.Checked) { $a += '--clockwise-azimuth' }
    $hz = 0.0
    if ([double]::TryParse($cutBox.Text, [System.Globalization.NumberStyles]::Float, [System.Globalization.CultureInfo]::InvariantCulture, [ref]$hz) -and $hz -gt 0) {
        $a += @('--min-reliable-hz', $hz.ToString([System.Globalization.CultureInfo]::InvariantCulture))
    }
    return $a
}
$setup.Add_Click({ [void](Test-SofaSupport $true) })
$convert.Add_Click({
    $in = $inBox.Text.Trim(); $out = $outBox.Text.Trim()
    if (-not $in -or -not (Test-Path $in)) { $log.AppendText("Choose an input file or folder first.`r`n"); return }
    if (-not $out) { $log.AppendText("Enter an output path.`r`n"); return }
    $needsSofa = if (Test-Path $in -PathType Container) { @(Get-ChildItem -LiteralPath $in -File | Where-Object { $_.Extension -eq '.sofa' }).Count -gt 0 } else { [System.IO.Path]::GetExtension($in).ToLower() -eq '.sofa' }
    if ($needsSofa -and -not (Test-SofaSupport $false)) { return }
    if (Test-Path $in -PathType Container) {
        $files = @(Get-ChildItem -LiteralPath $in -File | Where-Object { $_.Extension -in '.sofa', '.csv' } | Sort-Object Name)
        if (-not $files.Count) { $log.AppendText("No .sofa or .csv files in this folder.`r`n"); return }
        if (-not (Test-Path $out)) { [void](New-Item -ItemType Directory -Path $out) }
        $done = 0; $failed = @()
        foreach ($f in $files) {
            $name = Get-ProfileName $f.FullName
            $target = Join-Path $out ([System.IO.Path]::GetFileNameWithoutExtension($f.Name) + '.verbdir')
            if (Run-Tool (Get-ToolArgs $f.FullName $target $name)) { $done++ } else { $failed += $f.Name }
            [System.Windows.Forms.Application]::DoEvents()
        }
        $log.AppendText("`r`nFOLDER DONE: $done of $($files.Count) converted to $out`r`n")
        if ($failed.Count) { $log.AppendText("Failed: $($failed -join ', ')`r`n") }
        return
    }
    if (-not $nameBox.Text.Trim()) { $log.AppendText("Enter a profile name.`r`n"); return }
    [void](Run-Tool (Get-ToolArgs $in $out $nameBox.Text.Trim()))
})
$check.Add_Click({
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Filter = 'Verb Room directivity (*.verbdir)|*.verbdir'
    if ($d.ShowDialog() -eq 'OK') { [void](Run-Tool @('--validate', $d.FileName)) }
})

[void]$form.ShowDialog()
