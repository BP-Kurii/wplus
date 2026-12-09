/*
    Sample YARA rules for w+'s tests: valid, with the tricky parts of the language.
    Not real detections.
*/
import "pe"
import "math"
import "hash"

private rule IsPe
{
    condition:
        uint16(0) == 0x5A4D and uint32(uint32(0x3C)) == 0x00004550
}

rule Packed_Upx : packer upx
{
    meta:
        description = "UPX section names and the stub's signature"
        author = "w+ tests"
        score = 70
        enabled = true

    strings:
        $upx0 = "UPX0" ascii
        $upx1 = "UPX1"
        $stub = { 60 BE ?? ?? ?? ?? 8D BE ?? ?? ?? ?? 57 [0-8] 83 CD FF }   // pushad; mov esi, ...
        $slash = /[a-z]+\/[0-9]{2,}/ nocase

    condition:
        IsPe and (2 of ($upx*) or $stub at pe.entry_point) and not $slash
}

rule Suspicious_Strings
{
    strings:
        $cmd = "cmd.exe /c" nocase wide ascii
        $ps = "powershell" fullword nocase
        $b64 = "This program cannot" base64
        $xored = "http://" xor(1-255)
        $alt = { 4D 5A ( 90 00 | 50 00 ) 03 [2] ~00 }
        $ = "anonymous" private

    condition:
        filesize < 10MB and
        (#cmd > 2 or any of ($ps, $b64, $xored)) and
        for all i in (1..#alt) : (@alt[i] < 0x1000) and
        for any of ($cmd, $ps) : ( # >= 1 and @ > 0 ) and
        50% of them
}

rule Sections_And_Entropy
{
    condition:
        IsPe and
        for any i in (0..pe.number_of_sections - 1) : (
            pe.sections[i].name == ".text" and
            math.entropy(pe.sections[i].raw_data_offset, pe.sections[i].raw_data_size) > 7.2
        ) and
        hash.md5(0, 64) != "00000000000000000000000000000000" and
        pe.machine == pe.MACHINE_AMD64
}

global rule Not_Empty
{
    condition:
        filesize > 0
}
