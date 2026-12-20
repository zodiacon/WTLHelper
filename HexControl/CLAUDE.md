# HexControl

How to build and test is in the root `CLAUDE.md`.

`HexControl`: hex editor control (`BufferManager`/`MemoryBuffer`/`Selection`).

A buffer whose bytes may have no known value (memory that cannot be read) overrides `IBufferManager::IsReadable` (default: always true): the control shows and copies `??` for such a byte (`?` in the ASCII column) and refuses to overwrite it, with a beep.
