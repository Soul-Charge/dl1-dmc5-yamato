# =============================================================================
# lib_textsbin.ps1
#   DL1 x DMC5 Vergil [Yamato & Mirage Blades]
#   common_texts_all.bin read/write + in-place language-pak injection library.
#
#   Dot-sourced by install.ps1 / uninstall.ps1 / configure_mod.ps1:
#       . (Join-Path $PSScriptRoot 'lib_textsbin.ps1')
#
#   Container layout (verified against tools/scripts/textsbin.py, not guessed):
#       offset  size   meaning
#       0       4      u32   version      (must be == 1)
#       4       4      u32   entry_count
#       8       ...    entry_count records, packed back to back:
#                        u16   key_len      (byte count)
#                        u8[]  key          (ASCII / Latin-1)
#                        u16   value_len    (UTF-16 code units, NOT bytes)
#                        u16[] value        (value_len * 2 bytes, UTF-16LE)
#       No index section, no padding: the last record ends exactly at EOF.
#
#   Plan A+ (in-place incremental injection):
#       * the script pak never carries any text table;
#       * DW\Data[A-Za-z]{2}.pak and DW\Data<Lang>\Data\Maps\common_texts_all.bin
#         are patched in place, key by key, with a *.backup-pre-yamato snapshot
#         taken before the very first modification;
#       * uninstall removes ONLY the Yamato keys, never rolls a whole language
#         pak back, so other mods (HF Blades & co.) keep their own entries.
#
#   Compatibility constraints (Windows PowerShell 5.1 only):
#       * no PS7-only syntax (?: / ?? / multi-argument Join-Path);
#       * compression APIs loaded through Add-Type -AssemblyName;
#       * this file MUST stay UTF-8 with BOM (5.1 otherwise decodes it as GBK).
# =============================================================================

# ------------------------------ assembly loading ------------------------------
try {
    Add-Type -AssemblyName System.IO.Compression -ErrorAction Stop
} catch {
    # Already loaded under 5.1, ignore.
}
try {
    Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop
} catch {
    # Already loaded under 5.1, ignore.
}
if (-not ("System.IO.Compression.ZipFile" -as [type])) {
    throw "lib_textsbin.ps1: cannot load System.IO.Compression.FileSystem (ZipFile type missing)."
}

# ------------------------------ inline C# texts.bin codec ------------------------------
# Performance: a 20,098-entry / 1.2 MB common_texts_all.bin takes 180 s+ to
# parse + re-serialize + byte-compare in a pure PowerShell loop (it even hung
# during measurement). The three hot spots (binary parse / serialize / byte
# compare) are moved into inline C#, which drops the whole round trip to well
# below a second.
#
# Compatibility constraints:
#   * compiled only when the type is not loaded yet
#     (-not ('YamatoTextsBinCodec' -as [type])), so repeated dot-sourcing does
#     not recompile;
#   * the C# source stays within C# 5 syntax (Windows PowerShell 5.1 Add-Type
#     goes through CodeDom, which tops out at C# 5): no expression-bodied
#     members, no string interpolation, no out var, no ?. operator;
#   * BCL only: System, System.IO, System.Text and
#     System.Collections.Specialized (HashSet lives in mscorlib);
#   * the C# source stays pure ASCII: 5.1 Add-Type writes the source to a
#     temporary .cs file, and non-ASCII comments may end up decoded as ANSI.
if (-not ('YamatoTextsBinCodec' -as [type])) {
    $yamTbCodecSource = @'
using System;
using System.Collections;
using System.Collections.Generic;
using System.Collections.Specialized;
using System.IO;
using System.Text;

public static class YamatoTextsBinCodec
{
    private static readonly Encoding Latin1 = Encoding.GetEncoding(28591);
    private static readonly Encoding Utf16Le = Encoding.Unicode;

    // Parse: strict parser for common_texts_all.bin.
    // Layout: u32 version(==1) + u32 count + count * (u16 keyLen + key bytes
    //         + u16 valueLen(code units) + UTF-16LE value bytes).
    public static OrderedDictionary Parse(byte[] data)
    {
        if (data == null) { throw new InvalidDataException("Cannot parse a null byte array."); }
        int total = data.Length;
        if (total < 8)
        {
            throw new InvalidDataException(string.Format("common_texts_all.bin too short: {0} bytes (need at least 8).", total));
        }
        uint version = ReadU32(data, 0);
        if (version != 1)
        {
            throw new InvalidDataException(string.Format("Unexpected texts.bin version {0} (expected 1).", version));
        }
        uint count = ReadU32(data, 4);
        if (count > (uint)((total - 8) / 4))
        {
            throw new InvalidDataException(string.Format("Implausible entry count {0} for a {1} byte table.", count, total));
        }

        OrderedDictionary table = new OrderedDictionary();
        HashSet<string> seen = new HashSet<string>(StringComparer.Ordinal);
        int off = 8;
        int n = (int)count;
        for (int i = 0; i < n; i++)
        {
            if (off + 2 > total)
            {
                throw new InvalidDataException(string.Format("Truncated: no key_len for record {0} at 0x{1:X}.", i, off));
            }
            int keyLen = ReadU16(data, off);
            off += 2;
            if (off + keyLen + 2 > total)
            {
                throw new InvalidDataException(string.Format("Truncated: key of record {0} at 0x{1:X}.", i, off));
            }
            string key = Latin1.GetString(data, off, keyLen);
            off += keyLen;

            if (off + 2 > total)
            {
                throw new InvalidDataException(string.Format("Truncated: no value_len for record {0} at 0x{1:X}.", i, off));
            }
            int valLen = ReadU16(data, off);
            off += 2;
            int need = valLen * 2;
            if (off + need > total)
            {
                throw new InvalidDataException(string.Format("Truncated: value of record {0} at 0x{1:X}.", i, off));
            }
            string value = DecodeUtf16LeStrict(data, off, need);
            off += need;

            if (!seen.Add(key))
            {
                throw new InvalidDataException(string.Format("Duplicate key in common_texts_all.bin: '{0}' (record {1}).", key, i));
            }
            table.Add(key, value);
        }

        if (off != total)
        {
            throw new InvalidDataException(string.Format("Trailing garbage: {0} bytes after {1} records.", total - off, count));
        }
        return table;
    }

    // Serialize: write back in the exact insertion order of the OrderedDictionary.
    public static byte[] Serialize(OrderedDictionary table)
    {
        if (table == null) { throw new InvalidDataException("Cannot serialise a null table."); }
        int count = table.Count;
        if (count > 65535)
        {
            throw new InvalidDataException(string.Format("Too many entries for a texts.bin table: {0}.", count));
        }

        List<byte[]> keyBytesList = new List<byte[]>(count);
        List<byte[]> valBytesList = new List<byte[]>(count);
        long size = 8;
        IDictionaryEnumerator en = table.GetEnumerator();
        while (en.MoveNext())
        {
            string keyText = ToText(en.Key);
            string valText = ToText(en.Value);
            byte[] keyBytes = EncodeLatin1(keyText);
            byte[] valBytes = EncodeUtf16LeStrict(valText);
            int valLen = valBytes.Length / 2;
            if (keyBytes.Length > 65535)
            {
                throw new InvalidDataException(string.Format("Key too long ({0} bytes): {1}", keyBytes.Length, keyText));
            }
            if (valLen > 65535)
            {
                throw new InvalidDataException(string.Format("Value too long ({0} chars) for key: {1}", valLen, keyText));
            }
            keyBytesList.Add(keyBytes);
            valBytesList.Add(valBytes);
            size += 2 + keyBytes.Length + 2 + valBytes.Length;
        }

        byte[] output = new byte[size];
        int off = 0;
        WriteU32(output, off, 1u);
        off += 4;
        WriteU32(output, off, (uint)count);
        off += 4;
        for (int i = 0; i < count; i++)
        {
            byte[] kb = keyBytesList[i];
            byte[] vb = valBytesList[i];
            WriteU16(output, off, (ushort)kb.Length);
            off += 2;
            Buffer.BlockCopy(kb, 0, output, off, kb.Length);
            off += kb.Length;
            WriteU16(output, off, (ushort)(vb.Length / 2));
            off += 2;
            Buffer.BlockCopy(vb, 0, output, off, vb.Length);
            off += vb.Length;
        }
        return output;
    }

    // BytesEqual: length check first, then a byte-by-byte scan.
    public static bool BytesEqual(byte[] a, byte[] b)
    {
        if (object.ReferenceEquals(a, b)) { return true; }
        if (a == null || b == null) { return false; }
        int n = a.Length;
        if (n != b.Length) { return false; }
        for (int i = 0; i < n; i++)
        {
            if (a[i] != b[i]) { return false; }
        }
        return true;
    }

    private static int ReadU16(byte[] data, int offset)
    {
        return data[offset] | (data[offset + 1] << 8);
    }

    private static uint ReadU32(byte[] data, int offset)
    {
        uint v = (uint)data[offset];
        v |= (uint)data[offset + 1] << 8;
        v |= (uint)data[offset + 2] << 16;
        v |= (uint)data[offset + 3] << 24;
        return v;
    }

    private static void WriteU16(byte[] data, int offset, ushort value)
    {
        data[offset] = (byte)(value & 0xFF);
        data[offset + 1] = (byte)((value >> 8) & 0xFF);
    }

    private static void WriteU32(byte[] data, int offset, uint value)
    {
        data[offset] = (byte)(value & 0xFF);
        data[offset + 1] = (byte)((value >> 8) & 0xFF);
        data[offset + 2] = (byte)((value >> 16) & 0xFF);
        data[offset + 3] = (byte)((value >> 24) & 0xFF);
    }

    // Strict UTF-16LE decode: rejects unpaired surrogates, same as Python's
    // decode('utf-16-le'), so re-encoding is byte-for-byte lossless.
    private static string DecodeUtf16LeStrict(byte[] data, int offset, int byteCount)
    {
        if ((byteCount & 1) != 0)
        {
            throw new InvalidDataException(string.Format("Invalid UTF-16LE block: byte length {0} is odd.", byteCount));
        }
        char[] chars = new char[byteCount / 2];
        int n = 0;
        int i = 0;
        while (i < byteCount)
        {
            int cu = data[offset + i] | (data[offset + i + 1] << 8);
            if (cu >= 0xD800 && cu <= 0xDBFF)
            {
                if (i + 4 > byteCount)
                {
                    throw new InvalidDataException(string.Format("Invalid UTF-16LE block: truncated high surrogate at byte {0}.", offset + i));
                }
                int lo = data[offset + i + 2] | (data[offset + i + 3] << 8);
                if (lo < 0xDC00 || lo > 0xDFFF)
                {
                    throw new InvalidDataException(string.Format("Invalid UTF-16LE block: unpaired high surrogate U+{0:X4}.", cu));
                }
                chars[n++] = (char)cu;
                chars[n++] = (char)lo;
                i += 4;
            }
            else if (cu >= 0xDC00 && cu <= 0xDFFF)
            {
                throw new InvalidDataException(string.Format("Invalid UTF-16LE block: unexpected low surrogate U+{0:X4}.", cu));
            }
            else
            {
                chars[n++] = (char)cu;
                i += 2;
            }
        }
        return new string(chars, 0, n);
    }

    // Keys are Latin-1 (identical to ASCII for ASCII input), so they round-trip
    // byte for byte.
    private static byte[] EncodeLatin1(string text)
    {
        for (int i = 0; i < text.Length; i++)
        {
            int code = text[i];
            if (code > 255)
            {
                throw new InvalidDataException(string.Format("Key contains a non-Latin-1 character (U+{0:X4}): {1}", code, text));
            }
        }
        return Latin1.GetBytes(text);
    }

    // .NET silently replaces unpaired surrogates with U+FFFD, so reject them
    // before encoding to keep the round-trip lossless.
    private static byte[] EncodeUtf16LeStrict(string text)
    {
        for (int i = 0; i < text.Length; i++)
        {
            char c = text[i];
            if (c >= 0xD800 && c <= 0xDBFF)
            {
                if (i + 1 >= text.Length)
                {
                    throw new InvalidDataException("Value contains an unpaired UTF-16 surrogate and cannot be encoded losslessly.");
                }
                char lo = text[i + 1];
                if (lo < 0xDC00 || lo > 0xDFFF)
                {
                    throw new InvalidDataException("Value contains an unpaired UTF-16 surrogate and cannot be encoded losslessly.");
                }
                i++;
            }
            else if (c >= 0xDC00 && c <= 0xDFFF)
            {
                throw new InvalidDataException("Value contains an unpaired UTF-16 surrogate and cannot be encoded losslessly.");
            }
        }
        return Utf16Le.GetBytes(text);
    }

    private static string ToText(object value)
    {
        if (value == null) { return string.Empty; }
        string s = value as string;
        if (s != null) { return s; }
        return Convert.ToString(value);
    }
}
'@
    try {
        Add-Type -TypeDefinition $yamTbCodecSource -ErrorAction Stop
    } catch {
        throw ("lib_textsbin.ps1: failed to compile the inline C# texts.bin codec (YamatoTextsBinCodec): {0}" -f $_.Exception.Message)
    } finally {
        Remove-Variable -Name yamTbCodecSource -ErrorAction SilentlyContinue
    }
}

# ------------------------------ internal helpers ------------------------------

function Get-YamTbU16 {
    # little-endian u16
    param([byte[]]$Bytes, [int]$Offset)
    return ([int]$Bytes[$Offset]) -bor (([int]$Bytes[$Offset + 1]) -shl 8)
}

function Get-YamTbU32 {
    # little-endian u32
    param([byte[]]$Bytes, [int]$Offset)
    return ([uint32]$Bytes[$Offset]) `
        -bor (([uint32]$Bytes[$Offset + 1]) -shl 8) `
        -bor (([uint32]$Bytes[$Offset + 2]) -shl 16) `
        -bor (([uint32]$Bytes[$Offset + 3]) -shl 24)
}

function ConvertFrom-YamTbUtf16Le {
    # Strict UTF-16LE decoding: rejects lone surrogates (U+D800..U+DFFF) so the
    # behaviour matches Python decode('utf-16-le') and the re-encoded bytes are
    # byte-for-byte reproducible.
    param([byte[]]$Bytes, [int]$Offset, [int]$ByteCount)
    if ($ByteCount % 2 -ne 0) {
        throw ("Invalid UTF-16LE block: byte length {0} is odd." -f $ByteCount)
    }
    $sb = New-Object System.Text.StringBuilder
    $i = 0
    while ($i -lt $ByteCount) {
        $cu = ([int]$Bytes[$Offset + $i]) -bor (([int]$Bytes[$Offset + $i + 1]) -shl 8)
        if ($cu -ge 0xD800 -and $cu -le 0xDBFF) {
            # high surrogate: must be followed by a low surrogate
            if (($i + 4) -gt $ByteCount) {
                throw "Invalid UTF-16LE block: truncated high surrogate at byte {0}." -f ($Offset + $i)
            }
            $lo = ([int]$Bytes[$Offset + $i + 2]) -bor (([int]$Bytes[$Offset + $i + 3]) -shl 8)
            if ($lo -lt 0xDC00 -or $lo -gt 0xDFFF) {
                throw ("Invalid UTF-16LE block: unpaired high surrogate U+{0:X4}." -f $cu)
            }
            $sb.Append([char]$cu) | Out-Null
            $sb.Append([char]$lo) | Out-Null
            $i += 4
        }
        elseif ($cu -ge 0xDC00 -and $cu -le 0xDFFF) {
            throw ("Invalid UTF-16LE block: unexpected low surrogate U+{0:X4}." -f $cu)
        }
        else {
            $sb.Append([char]$cu) | Out-Null
            $i += 2
        }
    }
    return $sb.ToString()
}

function ConvertTo-YamTbUtf16Le {
    # Strict UTF-16LE encoding: .NET silently replaces lone surrogates with
    # U+FFFD, so they are rejected explicitly here.
    param([string]$Text)
    $bytes = [System.Text.Encoding]::Unicode.GetBytes($Text)
    $round = ConvertFrom-YamTbUtf16Le -Bytes $bytes -Offset 0 -ByteCount $bytes.Length
    if ($round -cne $Text) {
        throw "Value contains an unpaired UTF-16 surrogate and cannot be encoded losslessly."
    }
    return ,$bytes
}

function ConvertTo-YamTbLatin1 {
    # Keys use Latin-1 (identical to ASCII for ASCII input), so they round-trip
    # byte for byte.
    param([string]$Text)
    for ($i = 0; $i -lt $Text.Length; $i++) {
        $code = [int][char]$Text[$i]
        if ($code -gt 255) {
            throw ("Key contains a non-Latin-1 character (U+{0:X4}): {1}" -f $code, $Text)
        }
    }
    return ,([System.Text.Encoding]::GetEncoding(28591).GetBytes($Text))
}

function Get-YamTbNormalizedEntryName {
    # ZIP entry name normalization: unify separators + lowercase so lookups are
    # case-insensitive.
    param([string]$FullName)
    return ($FullName -replace '\\', '/').ToLowerInvariant()
}

function Find-YamTbZipEntry {
    # Look up a ZIP entry by normalized name (case-insensitive), keeping the
    # original FullName.
    param($Archive, [string]$NormalizedName)
    foreach ($entry in $Archive.Entries) {
        if ((Get-YamTbNormalizedEntryName $entry.FullName) -eq $NormalizedName) {
            return $entry
        }
    }
    return $null
}

function Read-YamTbZipEntryBytes {
    # Read all bytes of a single ZIP entry.
    param($Entry)
    $ms = New-Object System.IO.MemoryStream
    $stream = $Entry.Open()
    try {
        $stream.CopyTo($ms)
    } finally {
        $stream.Dispose()
    }
    $bytes = $ms.ToArray()
    $ms.Dispose()
    return ,$bytes
}

function Write-YamTbPakCopy {
    # Copy a ZIP (pak) entry by entry, preserving the original order, with the
    # ability to override or drop one entry.
    #   -OverrideNormalizedName : that entry is rewritten with $OverrideBytes
    #   -SkipNormalizedName     : that entry is dropped
    param(
        [string]$SourcePak,
        [string]$TargetPak,
        [string]$OverrideNormalizedName = '',
        [byte[]]$OverrideBytes = $null,
        [string]$SkipNormalizedName = ''
    )
    $src = [System.IO.Compression.ZipFile]::OpenRead($SourcePak)
    $fsOut = [System.IO.File]::Create($TargetPak)
    $zipOut = New-Object System.IO.Compression.ZipArchive($fsOut, [System.IO.Compression.ZipArchiveMode]::Create, $false)
    try {
        foreach ($entry in $src.Entries) {
            $norm = Get-YamTbNormalizedEntryName $entry.FullName
            if ($SkipNormalizedName -ne '' -and $norm -eq $SkipNormalizedName) {
                continue
            }
            $newEntry = $zipOut.CreateEntry($entry.FullName, [System.IO.Compression.CompressionLevel]::Optimal)
            try { $newEntry.LastWriteTime = $entry.LastWriteTime } catch { }
            if ($entry.Name -eq '') {
                # directory entry: keep it empty
                continue
            }
            $outStream = $newEntry.Open()
            try {
                if ($OverrideNormalizedName -ne '' -and $norm -eq $OverrideNormalizedName) {
                    $outStream.Write($OverrideBytes, 0, $OverrideBytes.Length)
                } else {
                    $inStream = $entry.Open()
                    try { $inStream.CopyTo($outStream) } finally { $inStream.Dispose() }
                }
            } finally {
                $outStream.Dispose()
            }
        }
    } finally {
        $zipOut.Dispose()
        $fsOut.Dispose()
        $src.Dispose()
    }
}

function Move-YamTbFileReplace {
    # Atomic replace: prefer File.Replace (NTFS ReplaceFile), fall back to a
    # forced copy, and always clean the temp file up.
    param([string]$TempPath, [string]$TargetPath)
    $replaced = $false
    try {
        [System.IO.File]::Replace($TempPath, $TargetPath, $null)
        $replaced = $true
    } catch {
        [System.IO.File]::Copy($TempPath, $TargetPath, $true)
        $replaced = $true
    } finally {
        if (Test-Path -LiteralPath $TempPath) {
            try { [System.IO.File]::Delete($TempPath) } catch { }
        }
    }
    return $replaced
}

function ConvertTo-YamTbRelativePath {
    # Path relative to GameRoot (backslash separated).
    param([string]$BasePath, [string]$Path)
    $out = $Path
    try {
        $baseFull = [System.IO.Path]::GetFullPath($BasePath)
        if ($baseFull.EndsWith('\') -or $baseFull.EndsWith('/')) {
            $baseFull = $baseFull.Substring(0, $baseFull.Length - 1)
        }
        $pathFull = [System.IO.Path]::GetFullPath($Path)
        if ($pathFull.StartsWith($baseFull + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
            $out = $pathFull.Substring($baseFull.Length + 1)
        }
    } catch {
        $out = $Path
    }
    return $out
}

function Resolve-YamTbPath {
    # Rooted paths are used as-is, relative paths are joined onto BasePath.
    param([string]$BasePath, [string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path)) { return "" }
    if ([System.IO.Path]::IsPathRooted($Path)) { return $Path }
    return (Join-Path $BasePath $Path)
}

# ============================ exported functions ============================

function Test-DlmmEnabled {
    <#
    .SYNOPSIS
        Reports whether the game folder runs Dying Light Mod Manager (DLMM).
    .DESCRIPTION
        DLMM counts as enabled only when $GameRoot\mods\mods.ini exists;
        when $GameRoot\mods\dlmm_config.ini is missing DLMM is considered
        enabled, otherwise the [General] EnableMod value is read and a value of
        "0" means disabled. Comment lines starting with ; or # and surrounding
        whitespace are ignored.
    #>
    [CmdletBinding()]
    param([Parameter(Mandatory = $true)][string]$GameRoot)

    if ([string]::IsNullOrWhiteSpace($GameRoot)) { return $false }

    $modsDir = Join-Path $GameRoot "mods"
    $modsIni = Join-Path $modsDir "mods.ini"
    if (-not (Test-Path -LiteralPath $modsIni)) { return $false }

    $cfgIni = Join-Path $modsDir "dlmm_config.ini"
    if (-not (Test-Path -LiteralPath $cfgIni)) { return $true }

    $section = ""
    $lines = [System.IO.File]::ReadAllLines($cfgIni, [System.Text.Encoding]::UTF8)
    foreach ($raw in $lines) {
        $line = $raw.Trim()
        if ($line.Length -eq 0) { continue }
        if ($line.StartsWith(";") -or $line.StartsWith("#")) { continue }
        if ($line.StartsWith("[") -and $line.EndsWith("]")) {
            $section = $line.Substring(1, $line.Length - 2).Trim()
            continue
        }
        $eq = $line.IndexOf("=")
        if ($eq -lt 0) { continue }
        if (-not $section.Equals("General", [System.StringComparison]::OrdinalIgnoreCase)) { continue }
        $key = $line.Substring(0, $eq).Trim()
        if (-not $key.Equals("EnableMod", [System.StringComparison]::OrdinalIgnoreCase)) { continue }
        $value = $line.Substring($eq + 1).Trim()
        if ($value -eq "0") { return $false }
        return $true
    }
    # No EnableMod under [General] (i.e. != 0) -> treated as enabled
    return $true
}

function Read-TextEntriesJson {
    <#
    .SYNOPSIS
        Reads the newtexts_cn.json / newtexts_en.json entry maps.
    .DESCRIPTION
        Reads the JSON object as UTF-8 and returns an OrderedDictionary in the
        original key order, with every value coerced to [string].
    #>
    [CmdletBinding()]
    param([Parameter(Mandatory = $true)][string]$JsonPath)

    if (-not (Test-Path -LiteralPath $JsonPath)) {
        throw ("Text entries JSON not found: {0}" -f $JsonPath)
    }
    $raw = [System.IO.File]::ReadAllText($JsonPath, [System.Text.Encoding]::UTF8)
    if ([string]::IsNullOrWhiteSpace($raw)) {
        throw ("Text entries JSON is empty: {0}" -f $JsonPath)
    }
    $obj = ConvertFrom-Json -InputObject $raw
    if ($null -eq $obj) {
        throw ("Text entries JSON does not contain an object: {0}" -f $JsonPath)
    }
    if ($obj -is [System.Array]) {
        throw ("Text entries JSON must be a JSON object (not an array): {0}" -f $JsonPath)
    }

    $table = New-Object System.Collections.Specialized.OrderedDictionary
    foreach ($prop in $obj.PSObject.Properties) {
        $value = $prop.Value
        if ($null -eq $value) {
            $text = ""
        } else {
            $text = [string]$value
        }
        $table.Add([string]$prop.Name, $text)
    }
    return $table
}

function Read-TextsBinBytes {
    <#
    .SYNOPSIS
        Parses a common_texts_all.bin byte stream.
    .DESCRIPTION
        Strict validation: the version must be 1, no record may run past the
        end of the buffer, parsing must land exactly on EOF, and duplicate keys
        are rejected.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][byte[]]$Bytes
    )

    if ($null -eq $Bytes) { throw "Cannot parse a null byte array." }

    # Hot path: the binary parsing runs entirely inside the inline C# codec
    # (YamatoTextsBinCodec). Validation semantics are identical to the former
    # byte-by-byte PowerShell implementation: version==1, no overrun, the parse
    # ends exactly at EOF, no duplicate keys (Ordinal comparison).
    return ,([YamatoTextsBinCodec]::Parse($Bytes))
}

function Write-TextsBinBytes {
    <#
    .SYNOPSIS
        Serializes an OrderedDictionary back into a common_texts_all.bin stream.
    .DESCRIPTION
        Writes the entries in the OrderedDictionary order: u32(1) + u32(count)
        + one record per entry.
    #>
    [CmdletBinding()]
    param([Parameter(Mandatory = $true)][System.Collections.Specialized.OrderedDictionary]$Table)

    if ($null -eq $Table) { throw "Cannot serialise a null table." }

    # Hot path: serialization runs inside the inline C# codec, writing the
    # entries in insertion order as
    # u32(1) + u32(count) + (u16 keyLen + key + u16 valLen + UTF-16LE value).
    return ,([YamatoTextsBinCodec]::Serialize($Table))
}

function Assert-TextsBinRoundTrip {
    <#
    .SYNOPSIS
        Round-trip self-check: byte-compares the re-serialized table with the
        original file and throws on any mismatch.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][byte[]]$OriginalBytes,
        [Parameter(Mandatory = $true)][System.Collections.Specialized.OrderedDictionary]$Table
    )

    $rebuilt = Write-TextsBinBytes -Table $Table
    if ($rebuilt.Length -ne $OriginalBytes.Length) {
        throw ("Round-trip size mismatch: original {0} bytes, re-serialised {1} bytes." -f $OriginalBytes.Length, $rebuilt.Length)
    }
    # Hot path: the byte comparison runs inside the inline C# codec; PowerShell
    # is only used to locate the first differing offset for a readable error.
    if (-not [YamatoTextsBinCodec]::BytesEqual($rebuilt, $OriginalBytes)) {
        for ($i = 0; $i -lt $rebuilt.Length; $i++) {
            if ($rebuilt[$i] -ne $OriginalBytes[$i]) {
                throw ("Round-trip byte mismatch at offset 0x{0:X}: original 0x{1:X2}, re-serialised 0x{2:X2}." -f $i, [int]$OriginalBytes[$i], [int]$rebuilt[$i])
            }
        }
        throw "Round-trip byte mismatch."
    }
    return $true
}

function Update-TextsBinLooseFile {
    <#
    .SYNOPSIS
        Updates a loose (unpacked) common_texts_all.bin.
    .DESCRIPTION
        read -> parse -> round-trip self-check -> upsert/remove -> write a temp
        file -> re-read & verify -> atomic replace. Returns @{ Changed = $false }
        when nothing changed.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [Parameter(Mandatory = $true)][ValidateSet("Upsert", "Remove")][string]$Mode,
        [Parameter()][System.Collections.Specialized.OrderedDictionary]$Entries,
        [Parameter()][string[]]$KeysToRemove,
        [string]$BackupSuffix = ".backup-pre-yamato"
    )

    if (-not (Test-Path -LiteralPath $FilePath)) {
        throw ("Loose texts file not found: {0}" -f $FilePath)
    }

    $bytes = [System.IO.File]::ReadAllBytes($FilePath)
    $table = Read-TextsBinBytes -Bytes $bytes
    Assert-TextsBinRoundTrip -OriginalBytes $bytes -Table $table | Out-Null

    $added = New-Object System.Collections.Generic.List[string]
    $updated = New-Object System.Collections.Generic.List[string]
    $removed = New-Object System.Collections.Generic.List[string]

    if ($Mode -eq "Upsert") {
        if ($null -eq $Entries) {
            throw "Mode 'Upsert' requires -Entries."
        }
        foreach ($key in @($Entries.Keys)) {
            $keyText = [string]$key
            $valText = [string]$Entries[$key]
            if ($table.Contains($keyText)) {
                if ([string]$table[$keyText] -cne $valText) {
                    $table[$keyText] = $valText
                    $updated.Add($keyText)
                }
            } else {
                $table.Add($keyText, $valText)
                $added.Add($keyText)
            }
        }
    } else {
        foreach ($key in @($KeysToRemove)) {
            $keyText = [string]$key
            if ($table.Contains($keyText)) {
                $table.Remove($keyText)
                $removed.Add($keyText)
            }
        }
    }

    if (($added.Count + $updated.Count + $removed.Count) -eq 0) {
        return @{ Changed = $false }
    }

    $backupPath = ""
    if ($Mode -eq "Upsert" -and -not [string]::IsNullOrEmpty($BackupSuffix)) {
        $backupPath = $FilePath + $BackupSuffix
        if (-not (Test-Path -LiteralPath $backupPath)) {
            [System.IO.File]::Copy($FilePath, $backupPath, $false)
        }
    }

    $tmpPath = $FilePath + ".tmp-yamato"
    try {
        $newBytes = Write-TextsBinBytes -Table $table
        [System.IO.File]::WriteAllBytes($tmpPath, $newBytes)

        # Re-read verification: the table must parse and every target key must
        # be in the expected state.
        $checkBytes = [System.IO.File]::ReadAllBytes($tmpPath)
        $checkTable = Read-TextsBinBytes -Bytes $checkBytes
        if ($Mode -eq "Upsert") {
            foreach ($key in @($Entries.Keys)) {
                $keyText = [string]$key
                if (-not $checkTable.Contains($keyText)) {
                    throw ("Verification failed: key '{0}' missing from rewritten file {1}." -f $keyText, $FilePath)
                }
                if ([string]$checkTable[$keyText] -cne [string]$Entries[$key]) {
                    throw ("Verification failed: key '{0}' value mismatch in rewritten file {1}." -f $keyText, $FilePath)
                }
            }
        } else {
            foreach ($key in @($KeysToRemove)) {
                if ($checkTable.Contains([string]$key)) {
                    throw ("Verification failed: key '{0}' still present after removal in {1}." -f [string]$key, $FilePath)
                }
            }
        }

        Move-YamTbFileReplace -TempPath $tmpPath -TargetPath $FilePath | Out-Null
    } catch {
        if (Test-Path -LiteralPath $tmpPath) {
            try { [System.IO.File]::Delete($tmpPath) } catch { }
        }
        throw
    }

    return @{
        Changed = $true
        Added   = $added.ToArray()
        Updated = $updated.ToArray()
        Removed = $removed.ToArray()
        Backup  = $backupPath
    }
}

function Update-TextsBinInPak {
    <#
    .SYNOPSIS
        Updates data/maps/common_texts_all.bin inside a .pak.
    .DESCRIPTION
        Opens the source pak read-only to locate the text entry (case-insensitive,
        original FullName preserved);
        missing -> @{ Skipped = $true; Changed = $false };
        no change -> @{ Skipped = $false; Changed = $false };
        changed -> backup -> write a *.tmp-yamato ZIP next to it (strictly in the
        original entry order, non-text entries keep their FullName and
        CompressionLevel::Optimal) -> re-open & verify -> atomic replace.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][string]$PakPath,
        [Parameter(Mandatory = $true)][ValidateSet("Upsert", "Remove")][string]$Mode,
        [Parameter()][System.Collections.Specialized.OrderedDictionary]$Entries,
        [Parameter()][string[]]$KeysToRemove,
        [string]$BackupSuffix = ".backup-pre-yamato"
    )

    if (-not (Test-Path -LiteralPath $PakPath)) {
        throw ("Pak not found: {0}" -f $PakPath)
    }

    $textNorm = "data/maps/common_texts_all.bin"
    $origCount = 0
    $origBytes = $null

    $archive = [System.IO.Compression.ZipFile]::OpenRead($PakPath)
    try {
        $origCount = $archive.Entries.Count
        $target = Find-YamTbZipEntry -Archive $archive -NormalizedName $textNorm
        if ($null -eq $target) {
            return @{ Skipped = $true; Changed = $false }
        }
        $origBytes = Read-YamTbZipEntryBytes -Entry $target
    } finally {
        $archive.Dispose()
    }

    $table = Read-TextsBinBytes -Bytes $origBytes
    Assert-TextsBinRoundTrip -OriginalBytes $origBytes -Table $table | Out-Null

    $added = New-Object System.Collections.Generic.List[string]
    $updated = New-Object System.Collections.Generic.List[string]
    $removed = New-Object System.Collections.Generic.List[string]

    if ($Mode -eq "Upsert") {
        if ($null -eq $Entries) {
            throw "Mode 'Upsert' requires -Entries."
        }
        foreach ($key in @($Entries.Keys)) {
            $keyText = [string]$key
            $valText = [string]$Entries[$key]
            if ($table.Contains($keyText)) {
                if ([string]$table[$keyText] -cne $valText) {
                    $table[$keyText] = $valText
                    $updated.Add($keyText)
                }
            } else {
                $table.Add($keyText, $valText)
                $added.Add($keyText)
            }
        }
    } else {
        foreach ($key in @($KeysToRemove)) {
            $keyText = [string]$key
            if ($table.Contains($keyText)) {
                $table.Remove($keyText)
                $removed.Add($keyText)
            }
        }
    }

    if (($added.Count + $updated.Count + $removed.Count) -eq 0) {
        return @{ Skipped = $false; Changed = $false }
    }

    $backupPath = ""
    if ($Mode -eq "Upsert" -and -not [string]::IsNullOrEmpty($BackupSuffix)) {
        $backupPath = $PakPath + $BackupSuffix
        if (-not (Test-Path -LiteralPath $backupPath)) {
            [System.IO.File]::Copy($PakPath, $backupPath, $false)
        }
    }

    $tmpPath = $PakPath + ".tmp-yamato"
    try {
        $newBytes = Write-TextsBinBytes -Table $table
        Write-YamTbPakCopy -SourcePak $PakPath -TargetPak $tmpPath -OverrideNormalizedName $textNorm -OverrideBytes $newBytes

        # Re-open verification: the entry count must match, the text entry must
        # parse and every target key must be in the expected state.
        $verify = [System.IO.Compression.ZipFile]::OpenRead($tmpPath)
        try {
            if ($verify.Entries.Count -ne $origCount) {
                throw ("Verification failed: rewritten pak has {0} entries, original had {1}." -f $verify.Entries.Count, $origCount)
            }
            $vEntry = Find-YamTbZipEntry -Archive $verify -NormalizedName $textNorm
            if ($null -eq $vEntry) {
                throw ("Verification failed: text entry missing from rewritten pak {0}." -f $PakPath)
            }
            $vBytes = Read-YamTbZipEntryBytes -Entry $vEntry
            $vTable = Read-TextsBinBytes -Bytes $vBytes
            if ($Mode -eq "Upsert") {
                foreach ($key in @($Entries.Keys)) {
                    $keyText = [string]$key
                    if (-not $vTable.Contains($keyText)) {
                        throw ("Verification failed: key '{0}' missing from rewritten pak {1}." -f $keyText, $PakPath)
                    }
                    if ([string]$vTable[$keyText] -cne [string]$Entries[$key]) {
                        throw ("Verification failed: key '{0}' value mismatch in rewritten pak {1}." -f $keyText, $PakPath)
                    }
                }
            } else {
                foreach ($key in @($KeysToRemove)) {
                    if ($vTable.Contains([string]$key)) {
                        throw ("Verification failed: key '{0}' still present after removal in {1}." -f [string]$key, $PakPath)
                    }
                }
            }
        } finally {
            $verify.Dispose()
        }

        Move-YamTbFileReplace -TempPath $tmpPath -TargetPath $PakPath | Out-Null
    } catch {
        if (Test-Path -LiteralPath $tmpPath) {
            try { [System.IO.File]::Delete($tmpPath) } catch { }
        }
        throw
    }

    return @{
        Skipped = $false
        Changed = $true
        Added   = $added.ToArray()
        Updated = $updated.ToArray()
        Removed = $removed.ToArray()
        Backup  = $backupPath
    }
}

function Remove-EntryFromPak {
    <#
    .SYNOPSIS
        Drops one entry from a .pak (e.g. the data/maps/common_texts_all.bin
        left over from a legacy install inside DW\Data3.pak).
    .DESCRIPTION
        entry missing -> @{ Changed = $false };
        entry present -> backup -> rewrite in the original entry order (dropping
        that entry) -> atomic replace.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][string]$PakPath,
        [Parameter(Mandatory = $true)][string]$EntryName,
        [string]$BackupSuffix = ".backup-pre-yamato"
    )

    if (-not (Test-Path -LiteralPath $PakPath)) {
        return @{ Changed = $false }
    }

    $skipNorm = Get-YamTbNormalizedEntryName $EntryName
    $found = $false
    $archive = [System.IO.Compression.ZipFile]::OpenRead($PakPath)
    try {
        $target = Find-YamTbZipEntry -Archive $archive -NormalizedName $skipNorm
        if ($null -ne $target) { $found = $true }
    } finally {
        $archive.Dispose()
    }
    if (-not $found) {
        return @{ Changed = $false }
    }

    $backupPath = ""
    if (-not [string]::IsNullOrEmpty($BackupSuffix)) {
        $backupPath = $PakPath + $BackupSuffix
        if (-not (Test-Path -LiteralPath $backupPath)) {
            [System.IO.File]::Copy($PakPath, $backupPath, $false)
        }
    }

    $tmpPath = $PakPath + ".tmp-yamato"
    try {
        Write-YamTbPakCopy -SourcePak $PakPath -TargetPak $tmpPath -SkipNormalizedName $skipNorm

        $verify = [System.IO.Compression.ZipFile]::OpenRead($tmpPath)
        try {
            $still = Find-YamTbZipEntry -Archive $verify -NormalizedName $skipNorm
            if ($null -ne $still) {
                throw ("Verification failed: entry '{0}' still present in rewritten pak {1}." -f $EntryName, $PakPath)
            }
        } finally {
            $verify.Dispose()
        }

        Move-YamTbFileReplace -TempPath $tmpPath -TargetPath $PakPath | Out-Null
    } catch {
        if (Test-Path -LiteralPath $tmpPath) {
            try { [System.IO.File]::Delete($tmpPath) } catch { }
        }
        throw
    }

    return @{ Changed = $true; Removed = $EntryName; Backup = $backupPath }
}

function Invoke-YamatoTextPatch {
    <#
    .SYNOPSIS
        Injects the Yamato localization entries into the game folder language
        packs and loose text tables, in place.
    .DESCRIPTION
        Scans $GameRoot\DW\Data*.pak and only handles the language packs matching
        ^Data[A-Za-z]{2}\.pak$ (Data0/1/2/3.pak and DataDLC*.pak are excluded):
          * DataCn.pak / DataTw.pak -> the Chinese entries
          * every other language pack (DataEn.pak / DataJp.pak ...) -> the
            English entries as a fallback
        The matching loose file
        $GameRoot\DW\Data<Lang>\Data\Maps\common_texts_all.bin is synchronized
        as well, covering both "language pak present" and "language folder
        present only" cases. Every returned path is relative to $GameRoot.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][string]$GameRoot,
        [Parameter(Mandatory = $true)][string]$CnJsonPath,
        [Parameter(Mandatory = $true)][string]$EnJsonPath
    )

    $cnTable = Read-TextEntriesJson -JsonPath $CnJsonPath
    $enTable = Read-TextEntriesJson -JsonPath $EnJsonPath

    $patchedPaks = New-Object System.Collections.Generic.List[string]
    $patchedLoose = New-Object System.Collections.Generic.List[string]
    $skippedPaks = New-Object System.Collections.Generic.List[string]
    $errors = New-Object System.Collections.Generic.List[string]
    $keys = New-Object System.Collections.Generic.List[string]

    foreach ($key in @($cnTable.Keys)) {
        $keys.Add([string]$key) | Out-Null
    }
    foreach ($key in @($enTable.Keys)) {
        if (-not $keys.Contains([string]$key)) {
            $keys.Add([string]$key) | Out-Null
        }
    }

    $dwDir = Join-Path $GameRoot "DW"
    $langPaks = @()
    if (Test-Path -LiteralPath $dwDir) {
        $langPaks = @(Get-ChildItem -LiteralPath $dwDir -Filter "Data*.pak" -File -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -match '^Data[A-Za-z]{2}\.pak$' })
    }

    $langCodes = New-Object System.Collections.Generic.List[string]

    foreach ($pak in $langPaks) {
        $m = [regex]::Match($pak.Name, '^Data([A-Za-z]{2})\.pak$')
        if (-not $m.Success) { continue }
        $lang = $m.Groups[1].Value
        if (-not $langCodes.Contains($lang)) { $langCodes.Add($lang) | Out-Null }

        $isChinese = ($lang -eq "Cn" -or $lang -eq "Tw")
        $entries = $cnTable
        if (-not $isChinese) { $entries = $enTable }

        $rel = ConvertTo-YamTbRelativePath -BasePath $GameRoot -Path $pak.FullName
        try {
            $res = Update-TextsBinInPak -PakPath $pak.FullName -Mode "Upsert" -Entries $entries
            if ($res.Changed) {
                $patchedPaks.Add($rel) | Out-Null
            } elseif ($res.Skipped) {
                $skippedPaks.Add($rel) | Out-Null
            }
        } catch {
            $errors.Add(("{0}: {1}" -f $rel, $_.Exception.Message)) | Out-Null
        }
    }

    # Loose files: covers both "the language pak exists" and "the language
    # folder exists" sources.
    if (Test-Path -LiteralPath $dwDir) {
        foreach ($dir in @(Get-ChildItem -LiteralPath $dwDir -Directory -ErrorAction SilentlyContinue)) {
            $m = [regex]::Match($dir.Name, '^Data([A-Za-z]{2})$')
            if (-not $m.Success) { continue }
            $lang = $m.Groups[1].Value
            if (-not $langCodes.Contains($lang)) { $langCodes.Add($lang) | Out-Null }
        }
    }

    foreach ($lang in @($langCodes)) {
        $isChinese = ($lang -eq "Cn" -or $lang -eq "Tw")
        $entries = $cnTable
        if (-not $isChinese) { $entries = $enTable }

        $mapsDir = Join-Path (Join-Path (Join-Path (Join-Path $GameRoot "DW") ("Data" + $lang)) "Data") "Maps"
        $loosePath = Join-Path $mapsDir "common_texts_all.bin"
        if (-not (Test-Path -LiteralPath $loosePath)) { continue }

        $rel = ConvertTo-YamTbRelativePath -BasePath $GameRoot -Path $loosePath
        try {
            $res = Update-TextsBinLooseFile -FilePath $loosePath -Mode "Upsert" -Entries $entries
            if ($res.Changed) {
                $patchedLoose.Add($rel) | Out-Null
            }
        } catch {
            $errors.Add(("{0}: {1}" -f $rel, $_.Exception.Message)) | Out-Null
        }
    }

    return @{
        PatchedPaks  = $patchedPaks.ToArray()
        PatchedLoose = $patchedLoose.ToArray()
        Keys         = $keys.ToArray()
        SkippedPaks  = $skippedPaks.ToArray()
        Errors       = $errors.ToArray()
    }
}

function Invoke-YamatoTextUnpatch {
    <#
    .SYNOPSIS
        Precisely removes the Yamato entries from the game folder language packs
        and loose text tables.
    .DESCRIPTION
        Merges the manifest records with the current DW\Data[A-Za-z]{2}.pak
        files and their loose counterparts, removes $Keys one by one and returns
        the paths relative to $GameRoot. The language packs are never rolled
        back as a whole, so entries owned by other mods stay untouched.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory = $true)][string]$GameRoot,
        [Parameter()][string[]]$Keys,
        [Parameter()][string[]]$ManifestPaks,
        [Parameter()][string[]]$ManifestLoose
    )

    $unpatchedPaks = New-Object System.Collections.Generic.List[string]
    $unpatchedLoose = New-Object System.Collections.Generic.List[string]
    $errors = New-Object System.Collections.Generic.List[string]

    $keyList = @()
    if ($null -ne $Keys) { $keyList = @($Keys) }
    if ($keyList.Count -eq 0) {
        return @{
            UnpatchedPaks  = @()
            UnpatchedLoose = @()
            Errors         = @()
        }
    }

    $pakPaths = New-Object System.Collections.Generic.List[string]
    $loosePaths = New-Object System.Collections.Generic.List[string]

    foreach ($p in @($ManifestPaks)) {
        if ([string]::IsNullOrWhiteSpace($p)) { continue }
        $full = Resolve-YamTbPath -BasePath $GameRoot -Path $p
        if (-not $pakPaths.Contains($full)) { $pakPaths.Add($full) | Out-Null }
    }
    foreach ($p in @($ManifestLoose)) {
        if ([string]::IsNullOrWhiteSpace($p)) { continue }
        $full = Resolve-YamTbPath -BasePath $GameRoot -Path $p
        if (-not $loosePaths.Contains($full)) { $loosePaths.Add($full) | Out-Null }
    }

    $dwDir = Join-Path $GameRoot "DW"
    $langCodes = New-Object System.Collections.Generic.List[string]
    if (Test-Path -LiteralPath $dwDir) {
        foreach ($pak in @(Get-ChildItem -LiteralPath $dwDir -Filter "Data*.pak" -File -ErrorAction SilentlyContinue |
                    Where-Object { $_.Name -match '^Data[A-Za-z]{2}\.pak$' })) {
            $m = [regex]::Match($pak.Name, '^Data([A-Za-z]{2})\.pak$')
            if (-not $m.Success) { continue }
            $lang = $m.Groups[1].Value
            if (-not $langCodes.Contains($lang)) { $langCodes.Add($lang) | Out-Null }
            if (-not $pakPaths.Contains($pak.FullName)) { $pakPaths.Add($pak.FullName) | Out-Null }
        }
    }

    foreach ($lang in @($langCodes)) {
        $mapsDir = Join-Path (Join-Path (Join-Path (Join-Path $GameRoot "DW") ("Data" + $lang)) "Data") "Maps"
        $loosePath = Join-Path $mapsDir "common_texts_all.bin"
        if (Test-Path -LiteralPath $loosePath) {
            if (-not $loosePaths.Contains($loosePath)) { $loosePaths.Add($loosePath) | Out-Null }
        }
    }

    foreach ($pakPath in @($pakPaths)) {
        if (-not (Test-Path -LiteralPath $pakPath)) { continue }
        $rel = ConvertTo-YamTbRelativePath -BasePath $GameRoot -Path $pakPath
        try {
            $res = Update-TextsBinInPak -PakPath $pakPath -Mode "Remove" -KeysToRemove $keyList
            if ($res.Changed) {
                $unpatchedPaks.Add($rel) | Out-Null
            }
        } catch {
            $errors.Add(("{0}: {1}" -f $rel, $_.Exception.Message)) | Out-Null
        }
    }

    foreach ($loosePath in @($loosePaths)) {
        if (-not (Test-Path -LiteralPath $loosePath)) { continue }
        $rel = ConvertTo-YamTbRelativePath -BasePath $GameRoot -Path $loosePath
        try {
            $res = Update-TextsBinLooseFile -FilePath $loosePath -Mode "Remove" -KeysToRemove $keyList
            if ($res.Changed) {
                $unpatchedLoose.Add($rel) | Out-Null
            }
        } catch {
            $errors.Add(("{0}: {1}" -f $rel, $_.Exception.Message)) | Out-Null
        }
    }

    return @{
        UnpatchedPaks  = $unpatchedPaks.ToArray()
        UnpatchedLoose = $unpatchedLoose.ToArray()
        Errors         = $errors.ToArray()
    }
}
