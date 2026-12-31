# 配布用の最新版 ZIP (dist\ViXR.zip) を作成する
# 任意で -DeployDir または環境変数 VIXR_DEPLOY_DIR / tools\deploy.local.txt 指定先へもコピー可能
#   powershell -ExecutionPolicy Bypass -File tools\make-zip.ps1
#   powershell -ExecutionPolicy Bypass -File tools\make-zip.ps1 -Build
param(
    [switch]$Build,
    [string]$DeployDir = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

if (-not $DeployDir) {
    if ($env:VIXR_DEPLOY_DIR) {
        $DeployDir = $env:VIXR_DEPLOY_DIR
    } else {
        $localCfg = Join-Path $PSScriptRoot 'deploy.local.txt'
        if (Test-Path $localCfg) {
            $DeployDir = (Get-Content $localCfg -TotalCount 1 -Encoding UTF8).Trim()
        }
    }
}

if ($Build) {
    & (Join-Path $root 'build.ps1') -NoDeploy
    if ($LASTEXITCODE -ne 0) { throw 'ビルドに失敗しました' }
}

$exe = Join-Path $root 'dist\ViXR.exe'
if (-not (Test-Path $exe)) { throw 'dist\ViXR.exe がありません。先に build.ps1 を実行してください。' }

$stage = Join-Path $root 'dist\package'
$dir = Join-Path $stage 'ViXR'
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $dir | Out-Null

Copy-Item $exe $dir -Force

# メモ帳の古い版でも文字化けしないよう BOM 付き UTF-8・CRLF で同梱
$readmeSrc = Join-Path $root 'package\README.txt'
if (Test-Path $readmeSrc) {
    $text = (Get-Content $readmeSrc -Raw -Encoding UTF8) -replace "`r?`n", "`r`n"
    [System.IO.File]::WriteAllText((Join-Path $dir 'README.txt'), $text, (New-Object System.Text.UTF8Encoding($true)))
}

$localZip = Join-Path $root 'dist\ViXR.zip'
if (Test-Path $localZip) { Remove-Item $localZip -Force }
Compress-Archive -Path $dir -DestinationPath $localZip -CompressionLevel Optimal
Remove-Item $stage -Recurse -Force

'{0}  ({1:N0} KB)' -f $localZip, ((Get-Item $localZip).Length / 1KB)

if ($DeployDir) {
    if (Test-Path $DeployDir) {
        $destZip = Join-Path $DeployDir 'ViXR.zip'
        Copy-Item $localZip $destZip -Force
        'Deployed -> {0}  ({1:N0} KB)' -f $destZip, ((Get-Item $destZip).Length / 1KB)
    } else {
        Write-Warning "DeployDir が見つかりません: $DeployDir"
    }
}
