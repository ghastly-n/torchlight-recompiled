# The sixteen Mach-O images of the Steam Mac build of Torchlight that get recompiled, where they
# sit inside TorchlightMac.app, and the base address each is loaded at in the 32-bit address space.
# The SHA-256 is of the i386 slice; it identifies the build the bridge was written against.
MODULES = [
    # name                       path inside TorchlightMac.app/Contents                                                         base        sha256 of the i386 slice
    ("Ogre",                      "Frameworks/Ogre.framework/Versions/A/Ogre",                                                    0x20000000, "bcdb14237715c2d45033058c1fbe0e9b5a1af45ecf5f4aa43384b7a48569c7e6"),
    ("CEGUI",                     "Resources/CEGUI.framework/Versions/A/CEGUI",                                                   0x21000000, "cae7a10c9d9f52173b85ab2b937f43e8eb76f8774a3f1e9635d99d11aeb91c92"),
    ("CEGUIOpenGLRenderer",       "Resources/CEGUIOpenGLRenderer.framework/Versions/A/CEGUIOpenGLRenderer",                       0x21400000, "41858f0c0146c2d0222d6fdf3d6a7224e439f424704ef4cf2b78febb796e2e84"),
    ("RenderSystem_GL",           "Frameworks/Ogre.framework/Versions/A/Resources/RenderSystem_GL.bundle/Contents/MacOS/RenderSystem_GL", 0x22000000, "ee394fcb58876cfc03332eb43be297c3eb5243ae2244a95b1cc2f3ebd83eb8f3"),
    ("Plugin_ParticleFX",         "Frameworks/Ogre.framework/Versions/A/Resources/Plugin_ParticleFX.bundle/Contents/MacOS/Plugin_ParticleFX", 0x22400000, "f9f1589f18f1bd7b8d88fad1913f137553081d1b88785a1ce4a47c3b21a54abe"),
    ("Plugin_OctreeSceneManager", "Frameworks/Ogre.framework/Versions/A/Resources/Plugin_OctreeSceneManager.bundle/Contents/MacOS/Plugin_OctreeSceneManager", 0x22800000, "3186644c3a7f7a1546354d0b89d7656c5b164d2d03e14d9516057e069c49f5e4"),
    ("CEGUIExpatParser",          "Resources/CEGUI.framework/Versions/A/Resources/CEGUIExpatParser.bundle/Contents/MacOS/CEGUIExpatParser", 0x22c00000, "a082bf59f59877e5dfc196e48a091484c99e3c862e77c56486dda3f203ef77bf"),
    ("expat",                     "Resources/CEGUI.framework/Versions/A/Resources/CEGUIExpatParser.bundle/Contents/Resources/expat.framework/Versions/A/expat", 0x22d00000, "942be8f8e2550274208c87e7ea275317eced4217d26b7a50159b9a82110adc7a"),
    ("CEGUIFalagardWRBase",       "Resources/CEGUI.framework/Versions/A/Resources/CEGUIFalagardWRBase.bundle/Contents/MacOS/CEGUIFalagardWRBase", 0x22e00000, "092d78a69a9cef8ce8263532faa3e564a4d3496ec9d2166cf17e64bdcc6e6b8e"),
    ("CEGUITGAImageCodec",        "Resources/CEGUI.framework/Versions/A/Resources/CEGUITGAImageCodec.bundle/Contents/MacOS/CEGUITGAImageCodec", 0x23000000, "fd1480ac908895c776dd159b85592401ba610c65a7a717a6313e970e35e5a4ba"),
    ("CEGUITinyXMLParser",        "Resources/CEGUI.framework/Versions/A/Resources/CEGUITinyXMLParser.bundle/Contents/MacOS/CEGUITinyXMLParser", 0x23100000, "f4c5d2d0dc88d9a54037f34208ba8a4127b864f1c7f2b144773cec482788fb16"),
    ("CEGUISILLYImageCodec",      "Resources/CEGUI.framework/Versions/A/Resources/CEGUISILLYImageCodec.bundle/Contents/MacOS/CEGUISILLYImageCodec", 0x23200000, "9a2c7e732895994e3148adc271363222725f89cb980b5a3f5e25d5b52251d335"),
    ("SILLY",                     "Resources/CEGUI.framework/Versions/A/Resources/CEGUISILLYImageCodec.bundle/Contents/Resources/SILLY.framework/Versions/A/SILLY", 0x23300000, "74f88a9cb2acdae0eda2eb59f9b05a0728421223e99cfb4404c73d09d195c4b6"),
    ("PCRE",                      "Resources/CEGUI.framework/Versions/A/Resources/PCRE.framework/Versions/A/PCRE",                 0x23400000, "d7ac24585e99af265c9dc09a522aa2b2b3d1ce3768eb75827adec67d1448d938"),
    ("freetype2",                 "Resources/CEGUI.framework/Versions/A/Resources/freetype2.framework/Versions/A/freetype2",       0x23600000, "a07df2e5975238b82c7407d260e54c352edc287d50711d541a80cf8b4d869fc8"),
    # the executable goes last: the linker binds weak symbols to it first, then to libraries in this order
    ("TorchlightMac",             "MacOS/TorchlightMac",                                                                          0x00000000, "762578a70867f2fcf5290b967863bfda560b5966f197113499cd7a9fd3577303"),
]
# The game data of the full version (Contents/Resources/Pak.zip). With any other, the game runs as the demo.
PAK_SHA256 = "975654dc591d17feb7772965a15f0262f320c7d618985d6faab4bba3dc2ec6c9"
# What to do with the stretches of __text that Ghidra's analysis leaves outside any function.
#   "saved"     make functions there and keep them (the default: in these libraries the gaps are
#               mostly real functions that are only reached through vtables and other pointers)
#   "separate"  export functions made there in a throw-away session, so the analysis database stays
#               as Ghidra left it; all of them are translated
#   "none"      leave them: in the executable the gaps are mostly pieces of functions that the analysis
#               cut short; the ones that are reachable are found by the discovery rounds
GAPS = {"TorchlightMac": "none", "Ogre": "separate"}
CODE_SECTIONS = ("__text", "__StaticInit", "__textcoal_nt", "__constructor", "__destructor")

def module_of(addr):
    """name of the module whose address range holds addr"""
    best = None
    for n, _, b, _ in sorted(MODULES, key=lambda m: m[2]):
        if b <= addr: best = n
    return best
