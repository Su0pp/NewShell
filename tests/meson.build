# `meson test -C build` builds and runs these; a plain build leaves them out.
scene_tests = executable('scene-tests', 'scenes.cpp', 'states.cpp', dependencies: shell, build_by_default: false)
test('scenes', scene_tests)

logic_tests = executable('logic-tests', 'logic.cpp', dependencies: shell, build_by_default: false)
test('logic', logic_tests, timeout: 120)

# Uses the whole shell, in a compositor without a screen. Skipped where a program for it is missing.
mouse = executable('mouse', 'mouse.cpp', protocol_headers, protocol_code, dependencies: wayland_client, build_by_default: false)
peer = executable('peer', 'peer.cpp', dependencies: systemd, build_by_default: false)
test('clicks', find_program('python3'), args: [files('clicks.py'), newshell, mouse, peer], depends: [newshell, newshell_greeter],
  timeout: 600, is_parallel: false)
