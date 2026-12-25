# Finds a real Python 3.11 or newer (offers to install one), then runs setup_android.py.
$ErrorActionPreference = 'Stop'

function Find-Python {
    $candidates = @()
    foreach ($base in "$env:LOCALAPPDATA\Programs\Python", "$env:LOCALAPPDATA\Python", $env:ProgramFiles) {
        if (Test-Path $base) {
            $candidates += Get-ChildItem $base -Directory | Where-Object { $_.Name -match '^(Python3|pythoncore-3)' } |
                ForEach-Object { Join-Path $_.FullName 'python.exe' }
        }
    }
    # WindowsApps holds Microsoft Store shortcuts: they can open a Store or update window instead of Python.
    $candidates += Get-Command python.exe -All -CommandType Application -ErrorAction SilentlyContinue |
        ForEach-Object { $_.Source } | Where-Object { $_ -notlike '*\WindowsApps\*' }
    foreach ($python in $candidates) {
        if (Test-Path $python) {
            & $python -c 'import sys; sys.exit(sys.version_info < (3, 11))'
            if ($LASTEXITCODE -eq 0) { return $python }
        }
    }
    return $null
}

$python = Find-Python
if (-not $python) {
    Write-Host 'Python 3.11 or newer is needed.'
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
        Write-Host 'Install it from https://www.python.org/downloads/ and run this again.'
        exit 1
    }
    if ((Read-Host 'Install Python 3.13 with winget now? [y/n]') -notmatch '^[yY]') { exit 1 }
    & winget install --exact --id Python.Python.3.13 --source winget
    $python = Find-Python
    if (-not $python) {
        Write-Host 'Python was not found after the installation. Close this window and run the setup again.'
        exit 1
    }
}
& $python (Join-Path $PSScriptRoot 'setup_android.py') @args
exit $LASTEXITCODE
