# MyFps repository instructions

## Build and test

MyFps is a single-player Unreal Engine 5.8 C++/Blueprint FPS prototype. `MyFps.uproject` selects the engine version, `.vsconfig` records the Windows toolchain components, and `Source\MyFpsEditor.Target.cs` and `Source\MyFps.Target.cs` define the Editor and Game targets for the single `MyFps` runtime module.

From the repository root in PowerShell, set `$ue` to your UE 5.8 installation. Close the editor before a full build; restart it after reflected C++ changes so it loads the rebuilt module.

```powershell
$ue = 'C:\Program Files\Epic Games\UE_5.8'
$project = (Resolve-Path 'MyFps.uproject').Path
& "$ue\Engine\Build\BatchFiles\Build.bat" MyFpsEditor Win64 Development "-Project=$project" -NoHotReloadFromIDE -NoLiveCoding -WaitMutex
```

Run the Unreal automation suite headlessly after building. Use `MyFps` for the whole suite, `MyFps.Weapons` for a group, or the full registered name for one test:

```powershell
$filter = 'MyFps.Movement.SlideStartSpeedBoost' # one test; use 'MyFps' for all
$report = Join-Path (Get-Location).Path 'Saved\Automation\Copilot'
& "$ue\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" $project /Engine/Maps/Entry `
  -unattended -NullRHI -nosound -nosplash -nop4 -NoLiveCoding -NoAutoSave -stdout `
  "-ExecCmds=Automation RunTests $filter" '-TestExit=Automation Test Queue Empty' "-ReportExportPath=$report"
```

Check the freshly generated `Saved\Automation\Copilot\index.json` for matched tests and their results, not just the queue-empty exit. Test names are registered in `Source\MyFps\Tests\FpsMovementTests.cpp` under `WITH_DEV_AUTOMATION_TESTS`; despite the filename, it covers movement, Quantum animation, weapon input, ammo and projectiles. Its `FMovementWorld` fixture loads the saved player/controller Blueprints in an isolated world and creates a real `ULocalPlayer` so native Character Movement processes jumps and input in UE 5.8. Use normal DX12 Play In Editor for rendering and level checks; the project defaults to DX12/SM6 with Lumen and Substrate.

## Architecture

- `Config\DefaultEngine.ini` starts `/Game/FirstPerson/Lvl_FirstPerson` and sets `BP_FirstPersonGameMode` as the global default. The actual main pawn is `BP_FirstPersonCharacter`, derived from `AArmedFpsCharacter` -> `AShooterCharacter` -> `AMyFpsCharacter`. The native `AMyFpsGameMode` is a stub, so check the saved Blueprint class defaults and map overrides when changing what spawns.
- `AMyFpsCharacter` owns traversal and stance/camera changes, using native `UCharacterMovementComponent` physics for sliding and jumping. The Horror variant shares the base but opts out of advanced movement with `bEnableAdvancedMovement`. The Shooter variant's player and AI share the weapon library with the default game; keep default-game weapon behavior in `AArmedFpsCharacter` or opt-in weapon settings.
- `AShooterCharacter` owns and spawns the player inventory. `AArmedFpsCharacter` layers on three fixed starting slots, weapon input, aim/holster, reload gestures and the owner-only wrist computer. Its world-space status widget follows the Quantum no-head mesh at `lowerarm_l`; Tab blends an independent left-arm IK pose, and map objectives stay on the HUD. Starting classes fall back to the pistol, rifle and grenade launcher Blueprints in `/Game/Variant_Shooter/Blueprints/Pickups/Weapons` at `BeginPlay`, preserving assigned Blueprint classes. `AShooterWeapon` owns firing cadence, magazine and reload state; `AShooterProjectile` owns hit processing and impact visuals.
- AI behavior spans `AShooterAIController`, the StateTree nodes in `ShooterStateTreeUtility`, and the saved `BP_ShooterNPC`/`ST_Shooter` assets. On `/Game/FirstPerson/PostOffice/Lvl_PostOffice`, `APostOfficeObjective` supplies the `Player` tag the sight task expects and tracks deaths of placed `PostOfficeGuard`-tagged NPCs. Its HUD, roster and navigation are map-local; the map uses Fab assets under `/Game/Fab/JustBStudios/1850sPostOffice` and is not the startup map.

## Repository conventions

- **Enhanced Input:** the local Blueprint controller supplies authored base contexts at priority 0. `AMyFpsCharacter::CreateMovementInput` and `AArmedFpsCharacter::CreateWeaponInput` create pawn-owned transient contexts at priorities 1 and 2. Preserve each layer's own binding handles and reset paths for cancel, focus loss, mapping rebuild and unpossession; do not clear the entire subsystem. Keep player-facing key changes in sync with the controls table in `README.md`.
- **Quantum pose and grip:** the full body evaluates `UQuantumLocomotionAnimInstance`; the owner-visible no-head mesh follows its leader pose rather than running an independent anim instance. The first-person weapon uses the `Weapon` socket and the world weapon uses `hand_r`, with per-slot presentation offsets. Switching weapons must not reset body animation or the pose follower.
- **Player-only ammo rules:** the armed player enables manual magazines (finite magazine, unlimited reserve); tap `R` reloads and hold `R` for 0.5 seconds toggles the equipped weapon's ammo mode. The shared weapon library also serves the template player and NPCs, so keep these rules opt-in. Snapshot ammo on the deferred projectile before it finishes spawning; do not recompute damage or visual scale from the current weapon at impact. Preserve both directions of the shooter/projectile movement ignore.
- **Unreal assets:** `/Game/...` resolves under `Content\`; saved Blueprint values are part of the runtime setup and can differ from native defaults. Use the Unreal Editor for asset and map changes, and include affected `Content\__ExternalActors__` packages when editing levels that store actors separately.
