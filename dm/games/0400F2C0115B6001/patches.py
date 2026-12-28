# The Legend of Zelda: Tears of the Kingdom – Nintendo Switch 2 Edition (0400F2C0115B6001): the rewriter's patches of this game's own builds. dm/tools/patch_nso.py loads every profile's
# patches.py and applies those of a module's NSO build ID; CUTS as described there ("Registered patches"). Patches of Nintendo SDK module builds are in dm/tools/sdk_patches.py
CUTS = {
  # 1.4.3 main: the prerendered movies' neural upscaler. After opening a movie the player (main+0x2c242e4) has its VideoRenderer make a MovieRenderer (main+0x2c26a8c: a 45 MB RouleauHeap,
  # then main+0x29642c8, which loads roulibr_nvn.dat and rouleau.ndsr) into +0x1a0 and sets the flag at +0x1a8. The renderer's draw (main+0x2c26b30) runs the networks when both are
  # set (main+0x2c26cd0..0x2c26cf4 → main+0x2964e48), else it draws the decoded Y and UV planes with an agl shader that converts them to RGB (main+0x2c26cfc → main+0x28efd84).
  # On an Adreno 840 every movie frame then held the GPU for 323 ms (a 1920x1080 movie at 30 fps, whose decoding took 5 ms): 3 pictures a second, and the phone's own screens slow with
  # them. A workaround for that platform limit, as Ocarina of Time's movie player (0400486024DEC000): the networks are written for the Switch 2's tensor instructions, which the
  # translator spells out (docs/reference/movies.md, "A game's neural movie upscaler holds the GPU for longer than a movie frame"). The renderer is never made: both fields keep the constructor's 0 (main+0x2c26720), which
  # the draw and the teardown (main+0x2c26ea8) test, and the caller does not read the result. The CPU boost the function asks for is dropped with it, as is the teardown's release of it
  '6fc84352f8ff29908d3e708f11be183a': [
    (0x2c26a8c, '7f2303d5', 'c0035fd6', 'movie renderer: pacibsp → ret (the neural upscaler is not made; the game draws the decoded picture itself)'),
  ],
}

# How general each patch is and could be (dm/tools/docs_patches.py "Binding", listed in docs/agents/game-patches.md): what, its binding now, the loosest it could have (goal),
# purpose, why; blocked or kept: why the gap stays open (cannot close yet, or left open on purpose); checked: what was checked on game files (else a judgement)
BINDING = [
    {'what': 'movie renderer: the decoded picture instead of the neural upscaler\'s', 'now': 'build', 'goal': 'game', 'purpose': 'frame rate',
     'why': 'a workaround: the networks cost 323 ms of GPU a movie frame on an Adreno 840; the game has the plain path itself, so the cut only takes it, and once the translated networks fit a movie frame the cut can go',
     'blocked': 'one build on hand; a function fingerprint could carry it over updates',
     'checked': '1.4.3 disassembly: the one caller, the draw\'s and the teardown\'s tests of the null renderer'},
]
