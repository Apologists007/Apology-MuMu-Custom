[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$FactoryInstaller,
    [Parameter(Mandatory)][string]$Output
)

$ErrorActionPreference = 'Stop'
$inputPath = (Resolve-Path -LiteralPath $FactoryInstaller).Path
$outputPath = [IO.Path]::GetFullPath($Output)
if ((Get-FileHash -LiteralPath $inputPath).Hash -cne '8C9EA96DE27AE3F38B936EB58C6CF4A66C51790CFB1A9F71BEF6D3363967183E') {
    throw 'This factory bootstrapper has not been approved'
}

# Resource 10/200/1033 in the approved PE. No vendor code is executed.
$source = [IO.File]::Open($inputPath, 'Open', 'Read', 'Read')
try {
    $target = [IO.File]::Open($outputPath, 'CreateNew', 'Write', 'None')
    try {
        $source.Position = 845720
        $remaining = 1135134192
        $buffer = [byte[]]::new(1MB)
        while ($remaining -gt 0) {
            $size = $source.Read($buffer, 0, [Math]::Min($remaining,$buffer.Length))
            if (!$size) {throw 'Incomplete resource'}
            $target.Write($buffer, 0, $size)
            $remaining -= $size
        }
        $target.Flush($true)
    } finally { $target.Dispose() }
} finally { $source.Dispose() }
if ((Get-FileHash -LiteralPath $outputPath).Hash -cne '9176374325A06CC1A9D08827A5A64E395D9632636ADEC447BEC0EED3CBB8C876') {
    Remove-Item -LiteralPath $outputPath
    throw 'Factory installer resource checksum mismatch'
}
