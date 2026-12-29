function Get-ApologyClientRoot {
    $current = Join-Path $env:ProgramData 'Apology\Client'
    if (Test-Path -LiteralPath (Join-Path $current 'Bluestacks.exe') -PathType Leaf) {
        return $current
    }
    $legacy = Join-Path $env:ProgramData 'XANTARES\Client'
    if (Test-Path -LiteralPath (Join-Path $legacy 'Bluestacks.exe') -PathType Leaf) {
        return $legacy
    }
    return $current
}

function Get-ApologyClientPaths([string]$ClientRoot) {
    $path = [IO.Path]::GetFullPath($ClientRoot).TrimEnd('\')
    $path
    $selected = Get-Item -LiteralPath $path -ErrorAction SilentlyContinue
    if ($selected.LinkType -eq 'Junction') {
        $selected.Target
        return
    }
    $legacy = Get-Item -LiteralPath (Join-Path $env:ProgramData 'XANTARES\Client') -ErrorAction SilentlyContinue
    if ($legacy.LinkType -eq 'Junction' -and $legacy.Target -eq $path) {
        $legacy.FullName
    }
}
