# Note

A lightweight native Windows text editor MVP inspired by Atom.

## Build

Open a Visual Studio Developer PowerShell, then run:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
.\build\Note.exe
```

The app is implemented with CMake, C++20, Win32 API, Common Controls, and the Windows RichEdit control. The source is structured so the editor control can be replaced by Scintilla/Lexilla in a later pass without rewriting the window, tab, file, menu, and localization layers.

## MVP Features

- Native Win32 window, menu, tab strip, editor area, and status bar.
- New, open, save, save as, close tab, exit.
- UTF-8 file loading/saving.
- Undo, redo, cut, copy, paste, select all.
- Find/replace using the standard Windows dialog.
- Chinese/English UI toggle.
- Dark modern theme with a monospaced programming font.
- Lightweight syntax coloring for Java, Kotlin, C, C++, HTML, and JSON by extension.
