BINDING = []

from engine_patches import sword_shield_path_lifetime, sword_shield_path_binding

MATCH_STUBS = {'main': [dict(sword_shield_path_lifetime, build_id="a3b75bcd3311385aeed67fbeeb79cbb7")]}
BINDING.append(dict(sword_shield_path_binding, now='build'))
