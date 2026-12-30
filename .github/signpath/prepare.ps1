# Run after verify_source.py, build_native.py, package.py and verify_package.py.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$installer = Join-Path $root 'installer'
$dest = Join-Path $root 'out/signpath-inputs'
if (Test-Path -LiteralPath $dest) { throw 'Use an empty build folder.' }
$release = [IO.File]::ReadAllText("$installer/Updates.cs")
if ($release -notmatch 'const string Build = "(\d+\.\d+\.\d+)"') { throw 'Missing version' }
$version = $Matches[1] + '.0'
$inputs = @('Play Time Crisis 4.exe','TC4 Updates.exe')
$setup = 'Time-Crisis-4-Windows-Setup.exe'
$payload = Get-Content -LiteralPath "$installer/payload.sha256"
foreach ($scope in 'launcher','setup') {
    [xml]$spec = Get-Content -Raw -LiteralPath "$PSScriptRoot/$scope.xml"
    $rules = @($spec.'artifact-configuration'.'zip-file'.'pe-file')
    $names = if ($scope -eq 'launcher') { $inputs } else { $setup }
    if (Compare-Object @($names) @($rules.path) -CaseSensitive) { throw "Unexpected inputs in $scope.xml" }
    foreach ($rule in $rules) {
        $path = Join-Path $installer $rule.path
        $meta = (Get-Item -LiteralPath $path).VersionInfo
        if ($meta.ProductName -cne $rule.'product-name' -or $meta.ProductVersion -cne $version -or
            $meta.FileVersion -cne $version) { throw "Incorrect product or version on $path" }
        $digest = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($scope -eq 'launcher' -and "$digest  app/$($rule.path)" -cnotin $payload) {
            throw "Input differs from verified payload: $path"
        }
    }
}
# Setup is subject to a separate payload review. Keep it out of the first request.
New-Item -ItemType Directory -Path $dest | Out-Null
foreach ($name in $inputs) { Copy-Item -LiteralPath (Join-Path $installer $name) -Destination $dest }
Write-Output "Staged two unsigned project executables for review, version $version."
