# Local build

## Requirements

1. Windows 10 or Windows 11 on x64
2. Visual Studio 2022 with Desktop development with C++
3. CMake 3.21 or newer
4. NSIS 3 for the installer

## Command

```powershell
.\build.ps1
```

Compiled files appear inside `release`.

## GitHub release

```powershell
git tag v1.2.0
git push origin v1.2.0
```
