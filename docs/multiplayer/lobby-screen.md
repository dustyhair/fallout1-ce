# Multiplayer lobby screen

The main menu has a sixth **Multiplayer** button using the original menu button art, typography, spacing, keyboard navigation, and sound. It opens a 640x480 lobby built around a Fallout-style hardware plate. The upper CRT reports player slots and the network state, the compact analog panel exposes the session controls, and the lower CRT carries party chat. On `multiplayer-four-player`, the original two-column display remains for two players; three- and four-player sessions show one compact row per slot.

The authored source plate lives at `assets/multiplayer/lobby-hardware-source.png`. Its 640x480 runtime BMP is converted to the Fallout palette when the lobby opens and is embedded into the executable during the build, so the installed game does not depend on a loose UI asset.

The lobby supports these actions:

- **Host** asks for a TCP port and the total player count (2–4 on the expansion branch), then starts listening.
- **Join** asks for a direct address in `host` or `host:port` form and the same total count as the host. Bracketed IPv6 addresses are also accepted.
- **Choose Character** opens the original premade/create/modify character screen and distributes the validated character sheet. The analog ready lever and red/green lamps reflect whether the local sheet was accepted.
- **Start Game** becomes available after every expected named player slot shows **Ready**.
- **Disconnect** closes the current session, and **Back** returns to the main menu while leaving an active session connected.

The physical controls retain the original numeric and mnemonic shortcuts. Arrow keys or Tab move the highlight, and Space activates the highlighted control. Enter opens the inline chat prompt whenever a peer is connected. Chat messages are printable ASCII, limited to 64 characters, and carried through the ordered lobby protocol with the authenticated host or guest player ID. The receive queue and visible history are bounded.

The connection status, link meter, readiness controls, player slots, and chat refresh while the screen is open. Command-line `--multiplayer-host` and `--multiplayer-join` sessions enter the same screen already connected; `--multiplayer-players=3` or `4` selects the expansion count.

## Integration coverage

The screen was exercised with two isolated X displays and real installed Fallout data. The host and guest connected over TCP, entered the redesigned lobby, and exchanged chat in both directions. The existing full-flow coverage selects the premade character, displays both `Max Stone` slots as ready, presses **Start Game**, and keeps both copies alive after loading Vault 13. The engine smoke test separately verifies the post-lobby command, result, and event exchange.
