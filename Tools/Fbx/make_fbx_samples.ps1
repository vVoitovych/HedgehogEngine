<#
.SYNOPSIS
Writes the FBX samples of Projects\FeatureTest\Assets\Models\Fbx.

Crate.fbx   A 2 m crate, its origin at its centre, textured by Crate.png: planks with an arrow pointing up on the
            sides, crossed boards on the top and bottom.
Crate.png   Its texture: the sides in the left half, the top in the right.
Strip.fbx   A 2 m high strip standing on its origin, skinned to two joints (Lower, and Upper at 1 m), with one clip,
            Wave (2 s, to loop): Upper leans 40 degrees to either side.

Both models are written as 3ds Max writes them, Z-up and in centimetres, which the engine turns into its own Y-up and
metres. The files are ours and carry no third-party content. They hold the least a reader needs, and have been read
only by ufbx, the engine's own.

.EXAMPLE
powershell -ExecutionPolicy Bypass -File Tools\Fbx\make_fbx_samples.ps1
#>
param(
    [string]$OutDir = (Join-Path $PSScriptRoot '..\..\Projects\FeatureTest\Assets\Models\Fbx')
)

$ErrorActionPreference = 'Stop'
$Invariant = [Globalization.CultureInfo]::InvariantCulture
$TicksPerSecond = 46186158000

function Format-Array([string]$Name, $Values) {
    $text = @($Values | ForEach-Object { ([IConvertible]$_).ToString($Invariant) }) -join ','
    return "${Name}: *$(@($Values).Count) {`na: $text`n}`n"
}

function Format-Property([string]$Name, [string]$Type, $Values) {
    $text = @($Values | ForEach-Object { ([IConvertible]$_).ToString($Invariant) }) -join ','
    return "P: `"$Name`", $Type,$text`n"
}

# Polygons are arrays of corners, each @(x, y, z, u, v); the points are not shared between polygons, so that each
# polygon is flat. Counter-clockwise seen from outside.
function Format-Geometry([long]$Id, $Polygons) {
    $points = @(); $corners = @(); $normals = @(); $uvs = @()
    foreach ($polygon in $Polygons) {
        $a = $polygon[0]; $b = $polygon[1]; $c = $polygon[2]
        $e = @(($b[0] - $a[0]), ($b[1] - $a[1]), ($b[2] - $a[2]))
        $f = @(($c[0] - $a[0]), ($c[1] - $a[1]), ($c[2] - $a[2]))
        $n = @(($e[1] * $f[2] - $e[2] * $f[1]), ($e[2] * $f[0] - $e[0] * $f[2]), ($e[0] * $f[1] - $e[1] * $f[0]))
        $length = [Math]::Sqrt($n[0] * $n[0] + $n[1] * $n[1] + $n[2] * $n[2])
        for ($i = 0; $i -lt $polygon.Count; $i++) {
            $index = $points.Count / 3
            # A polygon's last corner is written as its complement.
            $corners += $(if ($i -eq $polygon.Count - 1) { -$index - 1 } else { $index })
            $points += $polygon[$i][0..2]
            $uvs += $polygon[$i][3..4]
            $normals += @(($n[0] / $length), ($n[1] / $length), ($n[2] / $length))
        }
    }
    return "Geometry: $Id, `"Geometry::`", `"Mesh`" {`n" +
        (Format-Array 'Vertices' $points) + (Format-Array 'PolygonVertexIndex' $corners) + "GeometryVersion: 124`n" +
        "LayerElementNormal: 0 {`nVersion: 101`nName: `"`"`nMappingInformationType: `"ByPolygonVertex`"`n" +
        "ReferenceInformationType: `"Direct`"`n" + (Format-Array 'Normals' $normals) + "}`n" +
        "LayerElementUV: 0 {`nVersion: 101`nName: `"UV`"`nMappingInformationType: `"ByPolygonVertex`"`n" +
        "ReferenceInformationType: `"Direct`"`n" + (Format-Array 'UV' $uvs) + "}`n" +
        "LayerElementMaterial: 0 {`nVersion: 101`nName: `"`"`nMappingInformationType: `"AllSame`"`n" +
        "ReferenceInformationType: `"IndexToDirect`"`n" + (Format-Array 'Materials' @(0)) + "}`n" +
        "Layer: 0 {`nVersion: 100`nLayerElement:  {`nType: `"LayerElementNormal`"`nTypedIndex: 0`n}`n" +
        "LayerElement:  {`nType: `"LayerElementUV`"`nTypedIndex: 0`n}`n" +
        "LayerElement:  {`nType: `"LayerElementMaterial`"`nTypedIndex: 0`n}`n}`n}`n"
}

function Format-Node([long]$Id, [string]$Name, [string]$Type, $Translation) {
    return "Model: $Id, `"Model::$Name`", `"$Type`" {`nVersion: 232`nProperties70:  {`n" +
        (Format-Property 'Lcl Translation' '"Lcl Translation", "", "A"' $Translation) + "}`n}`n"
}

function Format-Material([long]$Id, [string]$Name, $Color) {
    return "Material: $Id, `"Material::$Name`", `"`" {`nVersion: 102`nShadingModel: `"phong`"`nMultiLayer: 0`n" +
        "Properties70:  {`n" + (Format-Property 'DiffuseColor' '"Color", "", "A"' $Color) +
        (Format-Property 'ShininessExponent' '"double", "Number", ""' @(20)) + "}`n}`n"
}

# What tells a bone's node from an empty one.
function Format-BoneAttribute([long]$Id) {
    return "NodeAttribute: $Id, `"NodeAttribute::`", `"LimbNode`" {`nTypeFlags: `"Skeleton`"`n}`n"
}

# Translation by z, as FBX writes a matrix.
function Format-Offset([string]$Name, [double]$Z) {
    return Format-Array $Name @(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, $Z, 1)
}

function Write-Fbx([string]$Name, [string]$Objects, $Links) {
    $connections = @($Links | ForEach-Object {
            if ($_.Count -gt 2) { "C: `"OP`",$($_[0]),$($_[1]), `"$($_[2])`"`n" } else { "C: `"OO`",$($_[0]),$($_[1])`n" }
        }) -join ''
    $int = '"int", "Integer", ""'
    $text = "; FBX 7.4.0 project file`nFBXHeaderExtension:  {`nFBXHeaderVersion: 1003`nFBXVersion: 7400`n" +
        "Creator: `"HedgehogEngine Tools/Fbx/make_fbx_samples.ps1`"`n}`n" +
        "GlobalSettings:  {`nVersion: 1000`nProperties70:  {`n" +
        (Format-Property 'UpAxis' $int @(2)) + (Format-Property 'UpAxisSign' $int @(1)) +
        (Format-Property 'FrontAxis' $int @(1)) + (Format-Property 'FrontAxisSign' $int @(-1)) +
        (Format-Property 'CoordAxis' $int @(0)) + (Format-Property 'CoordAxisSign' $int @(1)) +
        (Format-Property 'UnitScaleFactor' '"double", "Number", ""' @(1)) + "}`n}`n" +
        "Objects:  {`n$Objects}`nConnections:  {`n$connections}`n"
    [IO.File]::WriteAllText((Join-Path $OutDir $Name), $text.Replace("`n", "`r`n"), [Text.Encoding]::ASCII)
}

# An upright face from (x0, y0) to (x1, y1), seen from outside, left to right.
function New-Side([double]$X0, [double]$Y0, [double]$X1, [double]$Y1, [double]$Z0, [double]$Z1, [double]$V0, [double]$V1,
    [double]$U1) {
    return , @(@($X0, $Y0, $Z0, 0, $V0), @($X1, $Y1, $Z0, $U1, $V0), @($X1, $Y1, $Z1, $U1, $V1), @($X0, $Y0, $Z1, 0, $V1))
}

# The level faces of a box about the z axis, the texture's columns from U0 to U1 on each.
function New-Cap([double]$X, [double]$Y, [double]$Z, [bool]$Up, [double]$U0, [double]$U1) {
    $cap = @(@(-$X, -$Y, $Z, $U0, 0), @($X, -$Y, $Z, $U1, 0), @($X, $Y, $Z, $U1, 1), @(-$X, $Y, $Z, $U0, 1))
    if (-not $Up) { $cap = @($cap[3], $cap[2], $cap[1], $cap[0]) }
    return , $cap
}

function New-Sides([double]$X, [double]$Y, [double]$Z0, [double]$Z1, [double]$V0, [double]$V1, [double]$U1) {
    New-Side (-$X) (-$Y) $X (-$Y) $Z0 $Z1 $V0 $V1 $U1
    New-Side $X (-$Y) $X $Y $Z0 $Z1 $V0 $V1 $U1
    New-Side $X $Y (-$X) $Y $Z0 $Z1 $V0 $V1 $U1
    New-Side (-$X) $Y (-$X) (-$Y) $Z0 $Z1 $V0 $V1 $U1
}

function Write-Crate {
    $polygons = @()
    $polygons += New-Sides 100 100 -100 100 0 1 0.5
    $polygons += , (New-Cap 100 100 100 $true 0.5 1)
    $polygons += , (New-Cap 100 100 -100 $false 0.5 1)
    $objects = (Format-Geometry 1 $polygons) + (Format-Node 2 'Crate' 'Mesh' @(0, 0, 0)) +
        (Format-Material 3 'Wood' @(1, 1, 1)) +
        "Texture: 4, `"Texture::Wood`", `"`" {`nType: `"TextureVideoClip`"`nVersion: 202`n" +
        "FileName: `"Crate.png`"`nRelativeFilename: `"Crate.png`"`n}`n"
    Write-Fbx 'Crate.fbx' $objects @(@(2, 0), @(1, 2), @(3, 2), @(4, 3, 'DiffuseColor'))
}

function Write-CrateTexture {
    Add-Type -AssemblyName System.Drawing
    $bitmap = New-Object Drawing.Bitmap 256, 128, ([Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    $brush = { param($r, $g, $b) New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb($r, $g, $b)) }
    $light = & $brush 190 140 85; $board = & $brush 160 112 64; $gap = & $brush 92 60 32; $paint = & $brush 235 230 215
    $graphics.FillRectangle($light, 0, 0, 256, 128)
    foreach ($x in 0, 128) {
        for ($y = 0; $y -lt 128; $y += 32) { $graphics.FillRectangle($gap, $x, $y, 128, 2) }
        $graphics.FillRectangle($board, $x, 0, 128, 12); $graphics.FillRectangle($board, $x, 116, 128, 12)
        $graphics.FillRectangle($board, $x, 0, 12, 128); $graphics.FillRectangle($board, ($x + 116), 0, 12, 128)
    }
    # The sides' arrow, pointing up.
    $graphics.FillPolygon($paint, [Drawing.Point[]]@((New-Object Drawing.Point 64, 28), (New-Object Drawing.Point 92, 60),
            (New-Object Drawing.Point 36, 60)))
    $graphics.FillRectangle($paint, 56, 60, 16, 40)
    # The top's crossed boards.
    $graphics.FillRectangle($board, 182, 12, 20, 104); $graphics.FillRectangle($board, 140, 54, 104, 20)
    $graphics.Dispose()
    $bitmap.Save((Join-Path $OutDir 'Crate.png'), [Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
}

function Write-Strip {
    $segments = 8
    $polygons = @()
    for ($i = 0; $i -lt $segments; $i++) {
        $polygons += New-Sides 25 10 ($i * 25) (($i + 1) * 25) ($i / $segments) (($i + 1) / $segments) 1
    }
    $polygons += , (New-Cap 25 10 ($segments * 25) $true 0 1)
    $polygons += , (New-Cap 25 10 0 $false 0 1)

    # Upper takes over from Lower between 75 and 125 cm, so the bend is round.
    $lower = @{ Indexes = @(); Weights = @() }; $upper = @{ Indexes = @(); Weights = @() }
    $vertex = 0
    foreach ($polygon in $polygons) {
        foreach ($corner in $polygon) {
            $weight = [Math]::Min([Math]::Max(($corner[2] - 75) / 50, 0), 1)
            if ($weight -lt 1) { $lower.Indexes += $vertex; $lower.Weights += 1 - $weight }
            if ($weight -gt 0) { $upper.Indexes += $vertex; $upper.Weights += $weight }
            $vertex++
        }
    }
    $cluster = {
        param($id, $bone, $z)
        "Deformer: $id, `"SubDeformer::`", `"Cluster`" {`nVersion: 100`n" + (Format-Array 'Indexes' $bone.Indexes) +
        (Format-Array 'Weights' $bone.Weights) + (Format-Offset 'Transform' (-$z)) + (Format-Offset 'TransformLink' $z) +
        "}`n"
    }
    $times = @(0, 0.5, 1, 1.5, 2 | ForEach-Object { [long]($_ * $TicksPerSecond) })
    $curve = {
        param($id, $angles)
        "AnimationCurve: $id, `"AnimCurve::`", `"`" {`nDefault: 0`nKeyVer: 4008`n" + (Format-Array 'KeyTime' $times) +
        (Format-Array 'KeyValueFloat' $angles) + (Format-Array 'KeyAttrFlags' @(4)) +
        (Format-Array 'KeyAttrDataFloat' @(0, 0, 0, 0)) + (Format-Array 'KeyAttrRefCount' @($times.Count)) + "}`n"
    }
    $still = @(0, 0, 0, 0, 0)
    $objects = (Format-Geometry 1 $polygons) + (Format-Node 2 'Strip' 'Mesh' @(0, 0, 0)) +
        (Format-Material 3 'Rubber' @(0.1, 0.35, 0.6)) +
        (Format-Node 4 'Lower' 'LimbNode' @(0, 0, 0)) + (Format-Node 5 'Upper' 'LimbNode' @(0, 0, 100)) +
        (Format-BoneAttribute 15) + (Format-BoneAttribute 16) +
        "Deformer: 6, `"Deformer::`", `"Skin`" {`nVersion: 101`nLink_DeformAcuracy: 50`n}`n" +
        (& $cluster 7 $lower 0) + (& $cluster 8 $upper 100) +
        "AnimationStack: 9, `"AnimStack::Wave`", `"`" {`nProperties70:  {`n" +
        (Format-Property 'LocalStart' '"KTime", "Time", ""' @(0)) +
        (Format-Property 'LocalStop' '"KTime", "Time", ""' @($times[-1])) + "}`n}`n" +
        "AnimationLayer: 10, `"AnimLayer::Base`", `"`" {`n}`n" +
        "AnimationCurveNode: 11, `"AnimCurveNode::R`", `"`" {`nProperties70:  {`n" +
        (Format-Property 'd|X' '"Number", "", "A"' @(0)) + (Format-Property 'd|Y' '"Number", "", "A"' @(0)) +
        (Format-Property 'd|Z' '"Number", "", "A"' @(0)) + "}`n}`n" +
        (& $curve 12 $still) + (& $curve 13 @(0, 40, 0, -40, 0)) + (& $curve 14 $still)
    Write-Fbx 'Strip.fbx' $objects @(@(2, 0), @(1, 2), @(3, 2), @(4, 0), @(5, 4), @(6, 1), @(7, 6), @(4, 7), @(8, 6),
        @(5, 8), @(15, 4), @(16, 5), @(10, 9), @(11, 10),
        @(11, 5, 'Lcl Rotation'), @(12, 11, 'd|X'), @(13, 11, 'd|Y'), @(14, 11, 'd|Z'))
}

New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
Write-Crate
Write-CrateTexture
Write-Strip
Write-Host "Wrote Crate.fbx, Crate.png and Strip.fbx to $OutDir"
