"""Where the VU1 microcode lies in SLUS_210.41 (USA; the same bytes are in disc 2's SLUS_210.44) and where its
programs start. Numbers and hashes only."""

# File offset of the first VIF MPG packet, length in instruction pairs, SHA-256 of the microcode. The packets of an
# image follow each other and fill VU1 program memory from address 0.
IMAGES = [
    (0x21708C, 677, '071904002cb3e47c1570bfd0308b541b544c598c2b1fa356ecf680dff418bce5'),  # 0
    (0x2185DC, 259, '730e5fd66720b9d87fcf4ff868a135ab782a8f57d0d5e876978ee4e2110e7393'),  # 1
    (0x218E0C, 264, '2ecaf4b8521d41a6cac04f2d21a988ddb3b6ced051c5bcf73191f0f81ae6a373'),  # 2
    (0x21966C, 247, '3f87157e1fffaa460b0072a277fe2e592369eb6f28991f40f9172e59f045cdbc'),  # 3
    (0x219E3C, 243, 'c6d44cbc2e88d73660b95cc44f459cebee1eae140850e6fc0d17e8cdc70b71e2'),  # 4
    (0x21A5EC, 677, '0488abf8fce09257574719b727fb95fc19bb72790eba591537add15cc95e6ad2'),  # 5
    (0x21BB3C, 205, 'b8299e03976194c257b959b5abfde0435538755a0cc23d486e8724285e383a71'),  # 6
    (0x21C1BC, 345, 'e3212ca6317658a5c2ec686fde4aa3219633f83aca58429dbc5ee8149da32857'),  # 7
    (0x21CC9C, 384, 'c1357111a1317f0f163026096038173de0c33d70d5f5d173d65174482d09ae0a'),  # 8
    (0x21D8BC, 379, '3f5e5a8509000e916bf2df297e0b3e0c04f4050c140aefb02a1e18857e7c4a88'),  # 9
    (0x21E4AC, 231, '5d630c28fcaa2fce3d8065c553fe349899c26a83204f85f80a7c45467fe3bfb9'),  # 10
    (0x21EBFC, 298, '3fb98da4106afd63c63bd7ba7d3259e809d9b9bb06c85235c373074c6da331ff'),  # 11
    (0x21F56C, 955, 'fdb6302327546e1cce07504a3ad81234206e84aa477239c94fc17a6520955354'),  # 12
    (0x22136C, 873, 'f2f9cdda816684ba846a2481ada58f2ea2cef854a1cccd305d23c98c76f2b201'),  # 13
    (0x222EDC, 395, '184e911d92914d6d545e317eaf24eca2ba7604193612a8dc45c8272e8ea4f462'),  # 14
    (0x223B4C, 855, '9c3e1c6f41c7ec6698d8bed714b67dade721df694ace6b19f299bb680b1d50cc'),  # 15
    (0x22562C, 424, '6f08cb2801a59b5dc949618864b8acf690178be8005dd455144db82b7f57bcd0'),  # 16
    (0x22638C, 611, '9b5f7393712feee1555eb24a930777b47665fe83de362d539f48f828daec44c2'),  # 17
    (0x2276CC, 184, '6d135b936418de396510ddb1362ae1e195a9afaada2d7c226ce05d5e70dbc403'),  # 18
    (0x227C9C, 209, '97096670a16a175a6fc79519cf1b47cfb6854b1edb4439ab957a40a10104a6b9'),  # 19
    (0x22834C, 64, '3762e415c2fcee1eef576b4ce6f48b9e731233200333b560902fbf18697617df'),  # 20
    (0x22855C, 121, '4726774bae8dcc7e61e33caf0032bc5fc8550276ef84acd1970ad6c55b0f1e21'),  # 21
    (0x22893C, 262, '83efbf16de1bda5ea96757e5c03a38524a94c5a25f05759b788e6768338bdbe0'),  # 22
    (0x22918C, 123, '089364fc5e38a11bb44daca991f85f576da3357d9da302bd37abde85b3f8a2a9'),  # 23
    (0x22957C, 151, '5a61f0c9562459ef74a3c04a834df1f61ee12168de32a3ac9ba7dd43dc106fb0'),  # 24
]

# Programs in the order of the runtime's table (it takes the first whose words are all in VU1 memory):
# (images loaded one over the other, entry, key). The key is a hash of the entry and of every word the program can
# execute; the runtime knows a few programs by it. Where several images hold the same program, one of them is named.
#
# PLAYED: seen while playing the game. EXTRA_JR are jump targets seen there. The first program is image 5 where image 12
# was loaded before: a JR may go to any return address in program memory, also to those of the rest of image 12.
EXTRA_JR = (0x8D0, 0x1100)
PLAYED = [
    ((12, 5), 0x1E8, 0xD873C9C44AFD0E17), ((2,), 0x1E8, 0xB30A39638CDAA8D9), ((10,), 0x1E8, 0xB861ECE14B384A14),
    ((12,), 0x1E8, 0xE12AC94D257AF736), ((21,), 0x8, 0x4DE685649DC5F62F), ((5,), 0x1E8, 0xCD5AB21347D0C21A),
    ((0,), 0x0, 0x541DC3D7B351F4B4), ((0,), 0x168, 0x52EFDABE5F47D1AE), ((1,), 0x0, 0x8444CE61EDA67B97),
    ((0,), 0x170, 0xC85797AE80130B95), ((10,), 0x678, 0x3E92EAD83F892971), ((10,), 0x688, 0xFB05B350233A223E),
    ((17,), 0x1E8, 0x96281178769488A2), ((7,), 0x1E8, 0x10B3CF7871B6E792), ((21,), 0x0, 0xFCC29CDEB5E2C045),
    ((13,), 0x0, 0x5CDB42C3DA3A3A01), ((13,), 0x1E8, 0x69CA7F8FCC218A84),
]
PLAYED_DARK = [  # battles in dark areas
    ((9,), 0x1E8, 0x54961056034EBB9F), ((8,), 0x1E8, 0x280F2F29DAD11242), ((18,), 0x1E8, 0x2EE43D377008CDBE),
]
PLAYED_HEAVY = [  # one busy area
    ((3,), 0x1E8, 0xA6BDB144E14DD27C),
]
# Every other program: the entries the game uses, and the pair after each end of a program with more code behind it.
OTHERS = [
    ((0,), 0x1E8, 0x4E6123D38C968FCA), ((1,), 0x1E8, 0xFEBEA9E66E7156AA), ((4,), 0x1E8, 0x107A67DC4AB87D58),
    ((6,), 0x0, 0x2582319554EFDD6B), ((6,), 0x1E8, 0xD8C5824D036C2EE6), ((11,), 0x1E8, 0x6EE6E1E84AF2528F),
    ((12,), 0x0, 0xA2FDD0110006C916), ((14,), 0x1E8, 0xD0B6BE41DA7CBB95), ((15,), 0x1E8, 0x6027641501091804),
    ((16,), 0x168, 0x0A9416306F9B102B), ((16,), 0x170, 0xA3A2065BE9E6DD6C), ((16,), 0x1E8, 0x60FAA0E5FEFB19CE),
    ((19,), 0x1E8, 0xAA12DF7D1EBD6E3C), ((20,), 0x0, 0x043094F933463889), ((21,), 0x10, 0x9398992FCF98BBF7),
    ((21,), 0x20, 0x31F10005DA79B93B), ((21,), 0x180, 0x1EFDDA55660017A8), ((22,), 0x0, 0x093A1EEF4EB65D1A),
    ((22,), 0x8, 0xCA63CDC2D4F8ADA8), ((22,), 0x10, 0x08069F285848A890), ((22,), 0x20, 0x708AAFA378FA7765),
    ((22,), 0x1C8, 0x07F72336585539F8), ((22,), 0x3C8, 0x7343F5EC08FDF815), ((22,), 0x650, 0x0B5E8F893B9B4964),
    ((23,), 0x0, 0xD23CB3CB944B988D), ((23,), 0x8, 0xD842980756A6EE44), ((23,), 0x10, 0x227B56BA25EF639C),
    ((23,), 0x20, 0xADD162C4F242C2CF), ((23,), 0x180, 0xA092934A448C0FE7), ((23,), 0x300, 0x809EFB4484F918E9),
    ((24,), 0x8, 0x8329A53D1FB5533E), ((24,), 0x10, 0x7018DFC318627C06), ((24,), 0x180, 0xF363ACD1E09BA411),
    ((24,), 0x320, 0xF1D47BCF26763C5B),
]
