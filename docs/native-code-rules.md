# Native game code

Native game code is SBX's human-readable C++ implementation of the original game's functionality.

It is intended to be a codebase that can be read, debugged, and extended for modifications, not a direct transcription of the original PowerPC instructions.

These requirements apply to all code in `src/game/`.

## Code style

- Write plain, human-readable C++ from the first draft.
- Use named structs, named fields, named functions, ordinary loops, and normal control flow.
- Explain what the game is doing rather than documenting individual instructions.
- Never reproduce PowerPC-style code, register manipulation, raw memory offsets, or instruction-by-instruction translations.
- Use `unknown_<offset>` members for fields whose purpose has not yet been identified. Never access those fields through raw offsets.
- Every struct must include appropriate `GUEST_SIZE` and `GUEST_OFFSET` checks for known layouts.
- Type names are shared across `src/game/` (one `game::Wheel`, one `game::SceneLights`): a new struct gets a name no other header uses.

## Guest memory and functions

- Register access is restricted to thin `GUEST_FUNC` adapters (only for addresses the game reaches indirectly): argument extraction into typed pointers, and return values in r3 or f1 (`docs/native-code.md`, "Functions: typed entry points and adapters").
- Call native functions directly, with normal parameters and return values. Indirect calls (vtables, callbacks, tables) go through `Guest::CallAddress`, `Guest::CallVirtual` or `Guest::Call`, with a comment naming the called function.
- Only read-only image data below `0x82074000` may be represented as literals.
- Addresses at or above `0x82074000` are writable guest memory and must be read from guest memory when needed, even if the original image contains constants or zeros.
- A growable table (`Grow="extend"` in TABLES.xml) is read through its ref in `src/game/table_refs.h`, never its address (`docs/native-code.md`, "Growable tables"; `check_constants.py --grow`).
- An indirect call sets the argument registers the callee reads and nothing else; `Guest::Call` does this. The game was built with whole-program optimization, and a few callers read a register after a call when they know the callee doesn't touch it (String::Find's callers read r5 after the wildcard search): keep those where the call is still indirect.

## Leaving the Xbox code style

The goal is C++ that reads like a PC game's source, not like code shaped around the Xbox's registers and stack:

- Give each function a normal signature. The adapter for its address is the only place that reads registers or sets r3/f1.
- Call wrapped functions through the wrapper's typed entry point (`subtick/`, `hooks/`, `debug/`, renderer hooks), so the wrapper runs.
- Use host locals instead of the original's guest stack frame (`guest::StackFrame`), unless the record's address is handed to an indirect callee or stored in guest memory, or the stack-words rule below applies.
- Don't keep register contracts (r3 left as the original left it, leftover registers) except in an adapter an indirect caller depends on.
- One type per game object, in one header per object family. Before adding a struct, look for an existing one for the same object and extend it, rather than writing a second view.

## Checks for every converted file

- The static checks in `docs/native-code.md`, "Static checks".
- `sbx_pc/tools/native_gen/check_wide_args.py`: structs the game passes by value in 64-bit registers (two words to a register) must be handed on whole, and float arguments set.
- A play test of what the code touches (`docs/native-code.md`, "Play tests").

## Behavioral accuracy

- Preserve behavior that the game actually depends on.
- Do not reproduce incidental PowerPC execution quirks such as stack garbage, null-pointer reads, leftover registers, or NaN branch ordering unless a caller is demonstrated to depend on them.
- Stack words: keep the original's behavior. Where the original builds a record on its stack and hands it on or copies it with words it never writes, the native code leaves those words unwritten and copies what the original copies (padding included); it never writes 0 in their place. When records sit on the stack, the native function reserves the original's frame with `guest::StackFrame` at the original's size and builds them at the original's offsets, so the unwritten words hold what the stack held. A native caller whose callees build such records reserves its own original frame too, so theirs sit where they did. Note each such word in the function's notes.
- Float math is written plainly, in float: a single add, subtract, multiply or divide in float gives the console's result. Fused steps (fmadds, fnmsubs) are `float(std::fma(...))` where the exact result matters (the physics). Arguments in f1 are the callers' doubles.
- When behavior is uncertain, investigate the original implementation and its callers before deciding how to reproduce it.

## Naming

- Name code by what it does, not by the platform API it came from: generic input, storage, profile, rendering and networking terms (a profile name, not a gamertag; GPU and renderer terms, not the console GPU's names).
- No PowerPC terms in names (registers, instruction names).
- Networking and online calls only: note the Xbox Live origin in a comment (`// Xbox Live: XUserGetName`), since mapping them to EOS or another service goes through those equivalents. The note is a reference, not part of the name.
- Function and class names that refer to a file type use the type in capitals (`XPR::Create`, `TGA::ParseHeader`).

## Project organization

- New native game code belongs in `src/game/`.
- `src/hooks/` is reserved for SBX-specific functionality, such as the patch loader, custom music, autosave, and game fixes.
- Every native game implementation must use the `src/game/` structure.
- The register-oriented style (tables and register manipulation in `src/hooks/`) must not be reintroduced.
- std::list and std::string are the game's own (`std_list.cpp`, `std_string.cpp`) over its operator new and delete (`heap.cpp`).

## Generators

- Generators in `sbx_pc/tools/native_gen/` are tools for investigating and reading original implementations.
- Generated output is reference material, not production code.
- Never commit generator output directly without rewriting it into the required native C++ style.