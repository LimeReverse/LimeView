param (
    [Parameter()]
    [string]$Platform = "x64",

    [Parameter()]
    [string]$outputPath
)

$ErrorActionPreference = "Stop"

# Define the core project path relative to the script's location
$coreProjectPath = Join-Path -Path $PSScriptRoot -ChildPath "..\src\PicView.Core\PicView.Core.csproj"

# Load the .csproj file as XML
[xml]$coreCsproj = Get-Content -Path $coreProjectPath -Raw

# Update the Magick.NET architecture package reference cleanly (supports both Q8 and Q8-OpenMP naming)
$packageNodes = $coreCsproj.Project.ItemGroup.PackageReference | Where-Object {
    $_.Include -match '^Magick\.NET-Q\d+(?:-HDRI)?(?:-OpenMP)?-(x64|arm64)$'
}
if ($packageNodes) {
    foreach ($packageNode in $packageNodes) {
        $packageNode.Include = [regex]::Replace($packageNode.Include, '-(x64|arm64)$', "-$Platform")
    }
}

# Save the updated .csproj file
$coreCsproj.Save($coreProjectPath)

# Define the project path for the actual build target
$avaloniaProjectPath = Join-Path -Path $PSScriptRoot -ChildPath "..\src\PicView.Avalonia.Win32\PicView.Avalonia.Win32.csproj"

# Run dotnet publish for the Avalonia project (NativeAOT win-x64/win-arm64)
dotnet publish $avaloniaProjectPath --runtime "win-$Platform" --self-contained true --configuration Release --output $outputPath /p:PublishReadyToRun=true
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

# Remove debug symbols (.pdb can exceed 150 MB)
Get-ChildItem -Path $outputPath -Filter "*.pdb" -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
