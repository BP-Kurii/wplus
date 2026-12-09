# UDF samples for tst_archives, written by Windows' own IMAPI2 (no window, nothing
# burnt). Called by make_lzh_arj_iso_samples.py --udf with a folder to put into the image.
#   -FileSystems 7: ISO 9660 + Joliet + UDF (like Windows installation images); 4: UDF only.
#   -UdfRevision 0x250: UDF 2.50 (a metadata partition) instead of IMAPI2's default 1.02.
param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $true)][string]$Out,
    [int]$FileSystems = 7,
    [int]$UdfRevision = 0
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
public static class WPlusImageStream {
    public static void Save(object stream, string path) {
        var source = (IStream)stream;
        var buffer = new byte[1 << 16];
        IntPtr read = Marshal.AllocHGlobal(4);
        try {
            using (var file = File.Create(path)) {
                while (true) {
                    source.Read(buffer, buffer.Length, read);
                    int n = Marshal.ReadInt32(read);
                    if (n <= 0) break;
                    file.Write(buffer, 0, n);
                }
            }
        } finally {
            Marshal.FreeHGlobal(read);
        }
    }
}
"@

$image = New-Object -ComObject IMAPI2FS.MsftFileSystemImage
$image.FileSystemsToCreate = $FileSystems
$image.VolumeName = 'WPLUS_UDF'
if ($UdfRevision -ne 0) { $image.UDFRevision = $UdfRevision }
$image.Root.AddTree($Source, $false)
$result = $image.CreateResultImage()
[WPlusImageStream]::Save($result.ImageStream, $Out)
