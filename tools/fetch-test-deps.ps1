# Fetches what the tests build against into tests\external (not tracked, see .gitignore), at pinned commits:
#   injector          ThirteenAG/injector (with its safetyhook submodule and zydis): gameref.hpp, callbacks.h
#   hooking           ThirteenAG/Hooking.Patterns: callbacks.h
# The fixes bring their own copies of these. ImGui is not fetched here: it's the imgui submodule
# (tracking master).
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\fetch-test-deps.ps1

$ErrorActionPreference = 'Stop'
$root = Join-Path (Split-Path -Parent $PSScriptRoot) 'tests\external'
New-Item -ItemType Directory -Force -Path $root | Out-Null

function Fetch($name, $url, $commit)
{
    $dir = Join-Path $root $name
    if (Test-Path (Join-Path $dir '.git'))
    {
        $head = (git -C $dir rev-parse HEAD).Trim()
        if ($head -eq $commit) { Write-Host "$name $commit"; return $dir }
    }
    if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    git -C $dir init -q
    git -C $dir remote add origin $url
    git -C $dir fetch -q --depth 1 origin $commit
    if ($LASTEXITCODE -ne 0) { throw "fetch of $name failed" }
    git -C $dir -c advice.detachedHead=false checkout -q FETCH_HEAD
    Write-Host "$name $commit"
    return $dir
}

Fetch 'Vulkan-Headers' 'https://github.com/KhronosGroup/Vulkan-Headers' 'b32b336a4e540ca06c830c48deee337b6f5bca20' | Out-Null
$injector = Fetch 'injector' 'https://github.com/ThirteenAG/injector' '4af17c35774d08c85aeabb64a164bdc7c4ead5dc'
# The Direct3D 8 headers, which the Windows SDK no longer has: d3d8.h and what it includes
$d3d8 = Join-Path $root 'd3d8'
New-Item -ItemType Directory -Force -Path $d3d8 | Out-Null
foreach ($name in 'd3d8.h', 'd3d8types.h', 'd3d8caps.h')
{
    $file = Join-Path $d3d8 $name
    if (-not (Test-Path $file))
    {
        Invoke-WebRequest -UseBasicParsing -OutFile $file "https://raw.githubusercontent.com/ThirteenAG/WidescreenFixesPack/5af36b71/includes/minidx8/$name"
    }
}
Fetch 'injector\safetyhook' 'https://github.com/cursey/safetyhook' '19223663fb8a573253ffb2e82da87cc354bf5c16' | Out-Null
Fetch 'hooking' 'https://github.com/ThirteenAG/Hooking.Patterns' '460a47bc813085b66c79768531caab1ed5ea96fc' | Out-Null
