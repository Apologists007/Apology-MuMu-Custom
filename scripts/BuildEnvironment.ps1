function Set-ApologyBuildEnvironment([switch]$Qt) {
    if ($env:APOLOGY_MSVC_ROOT) {
        $msvc = $env:APOLOGY_MSVC_ROOT
        $includes = $env:APOLOGY_SDK_INCLUDE
        $libraries = $env:APOLOGY_SDK_LIB
        $sdkBin = $env:APOLOGY_SDK_BIN
        foreach ($path in @("$msvc\include", "$includes\um", "$libraries\um\x64", "$sdkBin\rc.exe")) {
            if (!(Test-Path -LiteralPath $path)) { throw "Incomplete explicit toolchain: $path. See BUILD.md." }
        }
        $env:INCLUDE = "$msvc\include;$includes\ucrt;$includes\shared;$includes\um;$includes\winrt"
        $env:LIB = "$msvc\lib\x64;$libraries\um\x64;$libraries\ucrt\x64"
        $env:Path = "$msvc\bin\Hostx64\x64;$sdkBin;$env:Path"
    } elseif ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
        throw 'Use an x64 Developer PowerShell for Visual Studio or configure the explicit toolchain in BUILD.md.'
    }
    foreach ($tool in 'cl.exe','rc.exe') {
        if (!(Get-Command $tool -ErrorAction SilentlyContinue)) { throw "Missing $tool. See BUILD.md." }
    }
    if ($Qt) {
        $root = $env:APOLOGY_QT_ROOT
        if (!$root -or !(Test-Path -LiteralPath "$root\bin\moc.exe") -or !(Test-Path -LiteralPath "$root\lib\Qt6Core.lib")) {
            throw 'Set APOLOGY_QT_ROOT to the Qt 6.8.3 MSVC x64 kit.'
        }
        $env:INCLUDE = "$env:INCLUDE;$root\include;$root\include\QtCore;$root\include\QtGui;$root\include\QtWidgets"
        $env:LIB = "$env:LIB;$root\lib"
        $env:Path = "$root\bin;$env:Path"
    }
}

function Get-ApologyObfuscationFlags {
    @('/DAPOLOGY_EXPERIMENTAL_OBFUSCATION', '/clang:-mllvm', '/clang:-enable-obfuscation',
        '/clang:-mllvm', '/clang:-obf-seed=10102', '/clang:-mllvm', '/clang:-obf-verify',
        '/clang:-mllvm', '/clang:-obf-verbose')
}
