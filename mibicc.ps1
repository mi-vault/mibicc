param(
    [Parameter(Position = 0)]
    [string]$File,
    [Alias("e")]
    [string]$Eval,
    [ValidateSet("linux", "windows")]
    [string]$Target = "linux",
    [switch]$Asm,
    [switch]$Help
)

$ErrorActionPreference = "Stop"

if ($Help) {
    Write-Host "Usage:"
    Write-Host "  .\mibicc.ps1 <file.c>          Compile and run a C file"
    Write-Host "  .\mibicc.ps1 -e `"<code>`"       Compile and run inline C code"
    Write-Host "  .\mibicc.ps1                   Interactive mode (type C code, blank line to run)"
    Write-Host "Options:"
    Write-Host "  -Target linux|windows          Target ABI (default: linux)"
    Write-Host "  -Asm                           Print generated x86-64 assembly instead of running"
    exit 0
}

$RepoWin = $PSScriptRoot
$RepoWsl = wsl -e wslpath -u $RepoWin
if ($LASTEXITCODE -ne 0) {
    Write-Error "Failed to resolve WSL path for $RepoWin"
    exit 1
}

function Invoke-MibiccSource {
    param([string]$CodeText, [string]$SourcePathWin)

    $tmpId = [System.Guid]::NewGuid().ToString("N").Substring(0, 8)
    $tmpInName = "tmp_run_$tmpId.c"
    $tmpAsmName = "tmp_run_$tmpId.s"
    $tmpBinName = "tmp_run_$tmpId"
    $tmpInWin = Join-Path $RepoWin $tmpInName

    try {
        if ($SourcePathWin) {
            if (-not (Test-Path $SourcePathWin)) {
                Write-Host "error: file not found: $SourcePathWin" -ForegroundColor Red
                return 1
            }
            $CodeText = Get-Content -Raw -Path $SourcePathWin
        }

        # Write UTF-8 without BOM so C tokenizer sees clean ASCII/UTF-8 bytes
        [System.IO.File]::WriteAllText($tmpInWin, $CodeText, (New-Object System.Text.UTF8Encoding($false)))

        # Build mibicc if binary is missing
        if (-not (Test-Path (Join-Path $RepoWin "mibicc"))) {
            wsl -e bash -c "cd '$RepoWsl' && make" | Out-Host
            if ($LASTEXITCODE -ne 0) { return $LASTEXITCODE }
        }

        wsl -e bash -c "cd '$RepoWsl' && ./mibicc --target=$Target '$tmpInName' -o '$tmpAsmName'" | Out-Host
        if ($LASTEXITCODE -ne 0) { return $LASTEXITCODE }

        if ($Asm) {
            Get-Content -Raw -Path (Join-Path $RepoWin $tmpAsmName) | Out-Host
            return 0
        }

        if ($Target -eq "windows") {
            Write-Host "Note: -Target windows emits Microsoft x64 assembly; pass -Asm to inspect it." -ForegroundColor Yellow
            return 0
        }

        wsl -e bash -c "cd '$RepoWsl' && gcc -no-pie -z noexecstack '$tmpAsmName' -o '$tmpBinName'" | Out-Host
        if ($LASTEXITCODE -ne 0) { return $LASTEXITCODE }

        wsl -e bash -c "cd '$RepoWsl' && ./$tmpBinName" | Out-Host
        $rc = $LASTEXITCODE
        Write-Host "Exit code: $rc" -ForegroundColor DarkGray
        return $rc
    }
    finally {
        Remove-Item -Force -ErrorAction SilentlyContinue `
            (Join-Path $RepoWin $tmpInName), `
            (Join-Path $RepoWin $tmpAsmName), `
            (Join-Path $RepoWin $tmpBinName)
    }
}

if ($Eval) {
    $code = $Eval
    if ($code -notmatch '\bmain\s*\(') {
        $code = "int main(void) { $code }"
    }
    $rc = Invoke-MibiccSource -CodeText $code
    exit $rc
}

if ($File) {
    $rc = Invoke-MibiccSource -SourcePathWin $File
    exit $rc
}

# Interactive mode
Write-Host "mibicc interactive runner (Ctrl+C to quit). Enter C code, then press Enter on an empty line:" -ForegroundColor Green
while ($true) {
    $lines = @()
    Write-Host -NoNewline "c> " -ForegroundColor Cyan
    while ($true) {
        $line = Read-Host
        if ([string]::IsNullOrWhiteSpace($line)) { break }
        $lines += $line
        Write-Host -NoNewline ".. " -ForegroundColor DarkCyan
    }
    if ($lines.Count -eq 0) { continue }
    $snippet = $lines -join "`n"
    if ($snippet -notmatch '\bmain\s*\(') {
        $snippet = "int main(void) { $snippet }"
    }
    $null = Invoke-MibiccSource -CodeText $snippet
}
