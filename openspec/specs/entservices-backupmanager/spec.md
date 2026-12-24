# BackupManager Plugin

## Purpose
Specifies the Thunder (WPEFramework) `BackupManager` plugin, which coordinates backup, restore and deletion of settings across every active plugin that offers the `IBackupProvider` interface.

## Overview
`BackupManager` is a Thunder plugin (callsign `org.rdk.BackupManager`) that exposes three JSON-RPC methods: `backupSettings`, `restoreSettings` and `deleteBackup`. The plugin stores no data itself. It validates the request, applies defaults, and fans the request out to the registered backup providers.

## Description
The plugin has two parts, built as two shared libraries:

- `BackupManager` is the in-process plugin. It implements `PluginHost::IPlugin` and `PluginHost::JSONRPC`, registers the generated `JBackupManager` JSON-RPC bindings, and owns the lifecycle of the out-of-process implementation.
- `BackupManagerImplementation` runs out of process. It implements `Exchange::IBackupManager` and `Exchange::IConfiguration`. It watches plugin activation and deactivation through `PluginHost::IPlugin::INotification`, and keeps a map of callsign to `Exchange::IBackupProvider*`.

Any plugin that answers `QueryInterface<Exchange::IBackupProvider>()` when it activates is registered as a provider. Each request carries an `Exchange::BackupContext` (`scenario`, `variant`, `persistentPath`) that is passed to every provider after defaults are applied.

```
 JSON-RPC client
      |  org.rdk.BackupManager.{backupSettings,restoreSettings,deleteBackup}
      v
 +----------------------+  Root<IBackupManager>, 5000 ms   +-------------------------------+
 | BackupManager        | -------------------------------> | BackupManagerImplementation   |
 | IPlugin + JSONRPC    |  IConfiguration::Configure(shell)|  - validate persistentPath    |
 +----------------------+                                  |  - apply defaults             |
                                                           |  - fan out to providers       |
                                                           +---------------+---------------+
          INotification::Activated / Deactivated                           |
          QueryInterface<IBackupProvider>                                  v
                                                       map<callsign, IBackupProvider*>
```

## Requirements

### Requirement: Plugin lifecycle
The plugin SHALL create the out-of-process `BackupManagerImplementation` root on `Initialize`, configure it through `Exchange::IConfiguration`, and register the JSON-RPC methods. `Initialize` SHALL return a non-empty error message when initialization fails. `Deinitialize` SHALL release all held interfaces, unregister the JSON-RPC methods, and terminate the remote connection.

#### Scenario: Root cannot be created
- **WHEN** `Root<IBackupManager>` returns null during `Initialize`
- **THEN** `Initialize` returns "BackupManager plugin could not be initialised"

#### Scenario: Configure fails or interface missing
- **WHEN** `IConfiguration` is unavailable on the root, or `Configure` returns a non-zero result
- **THEN** `Initialize` returns "BackupManager could not be configured"

#### Scenario: Out-of-process connection lost
- **WHEN** the remote connection with the plugin's connection id is deactivated
- **THEN** the plugin submits a `DEACTIVATED` job with reason `FAILURE` for itself

### Requirement: Backup provider registry
The implementation SHALL track, keyed by callsign, every plugin that exposes `Exchange::IBackupProvider`. A provider SHALL be added when its plugin is activated and SHALL be released and removed when it is deactivated. A callsign that is already registered SHALL NOT be registered a second time. All access to the registry SHALL be serialized by the admin lock.

#### Scenario: Provider plugin activates
- **WHEN** a plugin that implements `IBackupProvider` is activated
- **THEN** it is added to the registry under its callsign

#### Scenario: Non-provider plugin activates
- **WHEN** a plugin that does not implement `IBackupProvider` is activated
- **THEN** the registry is unchanged

#### Scenario: Provider deactivates
- **WHEN** a registered provider plugin is deactivated
- **THEN** its interface is released and the entry is removed

### Requirement: Backup settings
`BackupSettings` SHALL call `Backup` on every registered provider with the effective context. It SHALL continue to the remaining providers when one fails, and SHALL return `ERROR_GENERAL` if any provider failed. With no providers registered it SHALL return `ERROR_NONE`.

#### Scenario: All providers succeed
- **WHEN** every provider's `Backup` returns `ERROR_NONE`
- **THEN** `BackupSettings` returns `ERROR_NONE`

#### Scenario: One provider fails
- **WHEN** one provider's `Backup` fails
- **THEN** the remaining providers are still invoked and `BackupSettings` returns `ERROR_GENERAL`

#### Scenario: Default backup directory missing
- **WHEN** the effective path is the default path and it is not writable
- **THEN** the directory is created with mode 0700, and if that fails `BackupSettings` returns `ERROR_GENERAL` without calling providers

#### Scenario: Backup path not writable
- **WHEN** the effective path is not writable after any directory creation
- **THEN** `BackupSettings` returns `ERROR_INVALID_PARAMETER` without calling providers

### Requirement: Restore settings
`RestoreSettings` SHALL call `Restore` on every registered provider with the effective context. It SHALL continue to the remaining providers when one fails, and SHALL return `ERROR_GENERAL` if any provider failed. With no providers registered it SHALL return `ERROR_NONE`.

#### Scenario: One provider fails
- **WHEN** one provider's `Restore` fails
- **THEN** the remaining providers are still invoked and `RestoreSettings` returns `ERROR_GENERAL`

### Requirement: Delete backup
`DeleteBackup` SHALL call `Delete` on registered providers with the effective context and SHALL stop at the first provider that fails, returning `ERROR_GENERAL`. With no providers registered it SHALL return `ERROR_NONE`.

#### Scenario: A provider fails during delete
- **WHEN** a provider's `Delete` fails
- **THEN** no further providers are invoked and `DeleteBackup` returns `ERROR_GENERAL`

### Requirement: Context defaults
For all three operations, the implementation SHALL copy `scenario` unchanged, substitute `/opt/secure/persistent/settings_backup/` when `persistentPath` is empty, and substitute `generic` when `variant` is empty.

#### Scenario: Empty path and variant
- **WHEN** a request has an empty `persistentPath` and an empty `variant`
- **THEN** providers receive `/opt/secure/persistent/settings_backup/` and `generic`

### Requirement: Persistent path validation
For all three operations, a non-empty `persistentPath` other than the default path SHALL be rejected with `ERROR_INVALID_PARAMETER`, and no provider called, unless ALL of the following hold:
- it is absolute and contains no NUL byte
- it contains no `..` sequence
- it starts with one of `/opt/`, `/tmp/` or `/var/tmp/`
- every existing component below the prefix is a real directory (not a symlink, FIFO, device or file), checked without following symlinks and without blocking
- the deepest existing directory resolves inside one of the resolved allowed roots

#### Scenario: Traversal sequence
- **WHEN** the path contains `..`
- **THEN** the operation returns `ERROR_INVALID_PARAMETER`

#### Scenario: Relative path
- **WHEN** the path does not start with `/`
- **THEN** the operation returns `ERROR_INVALID_PARAMETER`

#### Scenario: Disallowed prefix
- **WHEN** the path is absolute but outside `/opt/`, `/tmp/` and `/var/tmp/`
- **THEN** the operation returns `ERROR_INVALID_PARAMETER`

#### Scenario: Symlink or non-directory component
- **WHEN** an existing path component is a symlink or not a directory
- **THEN** the operation returns `ERROR_INVALID_PARAMETER`

#### Scenario: Existing or not-yet-created directory
- **WHEN** the path is under an allowed prefix and is an existing directory or has not yet been created
- **THEN** the context reaches the providers

### Requirement: Plugin configuration
The plugin SHALL be configured with callsign `org.rdk.BackupManager`, precondition `Platform`, `autostart` false, and a configurable startup order (`PLUGIN_BACKUPMANAGER_STARTUPORDER`). The out-of-process root SHALL be loaded from `libWPEFrameworkBackupManagerImplementation.so`.

#### Scenario: Default activation
- **WHEN** Thunder starts
- **THEN** BackupManager is not started until it is explicitly activated

## Architecture / Design
The high-level architecture is two components in two layers. The diagram is in the Description section.

| Component | Layer | Source | Responsibility |
| :-- | :-- | :-- | :-- |
| `BackupManager` | in-process plugin module (`libWPEFrameworkBackupManager.so`) | `plugin/BackupManager.cpp`, `plugin/BackupManager.h` | Thunder `IPlugin` + `JSONRPC` front end: lifecycle, JSON-RPC registration, remote-connection monitoring |
| `BackupManagerImplementation` | out-of-process module (`libWPEFrameworkBackupManagerImplementation.so`) | `plugin/BackupManagerImplementation.cpp`, `plugin/BackupManagerImplementation.h` | `IBackupManager` and `IConfiguration` implementation: validation, defaults, provider registry, fan-out |
| `Module` | shared by both modules | `plugin/Module.cpp`, `plugin/Module.h` | Thunder module name and build reference declaration |
| `Notification` (nested in `BackupManager`) | in-process | `plugin/BackupManager.h` | `RPC::IRemoteConnection::INotification` sink that triggers deactivation when the remote connection dies |
| `MonitorObjects` (nested in `BackupManagerImplementation`) | out-of-process | `plugin/BackupManagerImplementation.h` | `PluginHost::IPlugin::INotification` sink that feeds `PluginActivated` and `PluginDeactivated`; `Unavailable` is ignored |

- `BackupManager` aggregates `Exchange::IBackupManager` from the remote root, so other plugins can call it over COM-RPC as well as JSON-RPC.
- Providers are invoked synchronously, in registry order, while the admin lock is held.
- Both modules link the Thunder Plugins and Definitions libraries and the `Helpers` library, and are built with C++11 (`plugin/CMakeLists.txt`).

## External Interfaces
JSON-RPC over Thunder, generated from `Exchange::IBackupManager` (`interfaces/IBackup.h`, `JBackupManager`).

| Method | Behaviour | Success result |
| :-- | :-- | :-- |
| `org.rdk.BackupManager.backupSettings` | Ask all providers to persist settings | `null` |
| `org.rdk.BackupManager.restoreSettings` | Ask all providers to restore settings | `null` |
| `org.rdk.BackupManager.deleteBackup` | Ask providers to delete backed-up data | `null` |

The method descriptions follow `Backup.md`, the generated API reference for `IBackupManager`.

- **backupSettings** invokes all registered backup providers and requests them to persist their settings into the location given by the supplied context, for the given scenario and variant.
- **restoreSettings** invokes all registered backup providers and requests them to restore their settings from the location given by the supplied context, for the given scenario and variant.
- **deleteBackup** locates the backup directory given by the context and removes all archived settings data for the given scenario and variant.

### Parameters (all three methods)
| Name | Type | Description |
| :-- | :-- | :-- |
| `scenario` | enum (string on the wire) | Scenario the operation is for. Documented value: `HOSPITALITY_RESET` |
| `variant` | string | Variant of the backup. Optional; defaults to `generic` |
| `persistentPath` | string | Filesystem path where backup data is stored persistently. Optional; defaults to `/opt/secure/persistent/settings_backup/`. Must satisfy "Persistent path validation" |

In `Backup.md` these are grouped as `params.context`; its examples show them flat (see Open Queries).

### Results
| Outcome | Wire result | Thunder code |
| :-- | :-- | :-- |
| Success | `null` | `ERROR_NONE` |
| Invalid or non-writable path | JSON-RPC error | `ERROR_INVALID_PARAMETER` |
| A provider failed, or the default directory could not be created | JSON-RPC error | `ERROR_GENERAL` |

No events are emitted.

### Examples
Request (adapted from `Backup.md`, using this plugin's callsign):

```json
{
    "jsonrpc": "2.0",
    "id": 0,
    "method": "org.rdk.BackupManager.backupSettings",
    "params": {
        "scenario": "HOSPITALITY_RESET",
        "variant": "generic",
        "persistentPath": "/opt/secure/persistent/settings_backup/"
    }
}
```

Response on success:

```json
{
    "jsonrpc": "2.0",
    "id": 0,
    "result": null
}
```

Command line usage:

```
curl -H 'content-type:text/plain;' --data-binary '{"jsonrpc": "2.0", "id": 0, "method": "org.rdk.BackupManager.backupSettings", "params": {"scenario": "HOSPITALITY_RESET", "variant": "generic", "persistentPath": "/opt/secure/persistent/settings_backup/"}}' http://127.0.0.1:9998/jsonrpc
```

`restoreSettings` and `deleteBackup` use the same request shape and the same `null` success result.

## Performance
No numeric performance targets are defined in the code or docs, so none are invented here. The following measurable characteristics follow from the implementation:

- Root creation: `Initialize` waits at most 5000 ms for the out-of-process root (`Root<IBackupManager>(…, 5000, …)`).
- Request latency: each operation is serial and synchronous, so latency is the sum of the providers' own latencies plus validation. Providers are not called in parallel and no per-provider timeout exists.
- Concurrency: requests and provider registration share one admin lock, so a slow provider delays other requests and plugin (de)activation handling.
- Validation cost: path validation does a bounded walk of the path components with `openat(O_PATH|O_NOFOLLOW)`, which never blocks on FIFOs or devices.
- Memory: the registry holds one interface pointer per active provider.

Validation results: no automated performance test or benchmark exists. The L1 and L2 tests are functional only, and no results are recorded (see Open Queries).

## Security
### Threat model
The `persistentPath` parameter is caller-controlled and is handed to providers that read, write and delete files under it. The threats addressed are:
- Path traversal (`..`) or relative paths that point providers at files outside the backup area.
- Paths outside the approved roots (`/opt/`, `/tmp/`, `/var/tmp/`), including paths that reach protected system locations.
- Symlinks planted in the path (or swapped in later) that redirect a backup, restore or delete to an unintended location.
- FIFOs, devices or regular files in the path that could block the plugin or be treated as a directory.
- Embedded NUL bytes that make C-string consumers see a different path than the one validated.

### Security requirements
- The implementation MUST validate every non-empty `persistentPath` other than the default path before calling any provider (see "Persistent path validation").
- A request with an invalid path MUST NOT reach any provider and MUST fail with `ERROR_INVALID_PARAMETER`.
- The validation MUST NOT follow symlinks and MUST NOT block on special files; it uses `openat(O_PATH|O_NOFOLLOW)` and `/proc/self/fd` resolution.
- The default backup directory MUST be created with mode 0700.
- The default path is trusted and skips validation.
- The hardening was added under RDKEMW-24515.

### Security validation
L1 tests cover traversal, relative paths, disallowed prefixes, valid paths, and unsafe paths never reaching a provider (`PathTraversalRejected`, `RelativePathRejected`, `InvalidPrefixRejected`, `ValidPathAccepted`, `UnsafePathsNeverReachProvider`, `ExistingAndNewDirectoriesReachProvider`). The L2 test `BackupSettings_CustomPathFailure` checks that an unusable custom path returns `ERROR_INVALID_PARAMETER`.

## Versioning & Compatibility
- **Scheme:** the plugin API follows semantic versioning (major.minor.patch). The current API version is 1.0.0 (`API_VERSION_NUMBER_*` in `BackupManager.cpp`), and the implementation is registered as version 1.0.
- **Releases:** releases are tagged (1.0.4, 1.0.5 and 1.0.6 are in the changelog) and recorded in the root `CHANGELOG.md`. `plugin/CHANGELOG.md` holds the rules for writing changelog entries.
- **Compatibility:** the three JSON-RPC methods and the `BackupContext` fields are the compatibility surface. No breaking or deprecated change is recorded in the changelog. Backward and forward compatibility guarantees (for example for new `scenario` values) are not written down; see Open Queries.
- **Migration:** no migration or upgrade steps exist. Defaults (`generic` variant and the default path) keep requests that omit these fields working.

## Conformance Testing & Validation
- **Automated tests:** L1 unit tests (`Tests/L1Tests/tests/test_BackupManager.cpp`) use a provider mock and cover success and failure per operation, no-provider cases, path traversal, relative path, invalid prefix, valid path, empty-path default, and unsafe or new directories.
- **L2 tests** (`Tests/L2Tests/tests/BackupManager_L2Test.cpp`) cover backup/restore round-trips with PersistentStore and UserSettings as real providers, a custom-path failure, and delete.
- **CI:** the `L1-tests.yml` and `L2-tests.yml` workflows run these test suites in GitHub Actions on changes.
- **How to run:** `Tests/README.md` documents the test layout and how to run the L1 and L2 tests locally. The gtest and gmock mocks live in `entservices-testframework`.
- **Results:** results are tracked as the pass/fail status of the CI workflows. The tests are functional; there is no performance or fuzz test.

## Covered Code
- plugin/BackupManager.cpp:
    - BackupManager::BackupManager
    - BackupManager::~BackupManager
    - BackupManager::Initialize
    - BackupManager::Deinitialize
    - BackupManager::Information
    - BackupManager::Deactivated
- plugin/BackupManager.h:
    - BackupManager::Notification::Activated
    - BackupManager::Notification::Deactivated
- plugin/BackupManagerImplementation.cpp:
    - isValidBackupPath
    - lock
    - BackupManagerImplementation::BackupManagerImplementation
    - BackupManagerImplementation::~BackupManagerImplementation
    - BackupManagerImplementation::Configure
    - BackupManagerImplementation::MakeContext
    - BackupManagerImplementation::BackupSettings
    - BackupManagerImplementation::RestoreSettings
    - BackupManagerImplementation::DeleteBackup
    - BackupManagerImplementation::PluginActivated
    - BackupManagerImplementation::PluginDeactivated
- plugin/BackupManagerImplementation.h:
    - BackupManagerImplementation::Configure
    - BackupManagerImplementation::BackupSettings
    - BackupManagerImplementation::RestoreSettings
    - BackupManagerImplementation::DeleteBackup
    - BackupManagerImplementation::PluginActivated
    - BackupManagerImplementation::PluginDeactivated
    - BackupManagerImplementation::MakeContext
    - BackupManagerImplementation::MonitorObjects::Activated
    - BackupManagerImplementation::MonitorObjects::Deactivated
    - BackupManagerImplementation::MonitorObjects::Unavailable
- plugin/Module.cpp
- plugin/Module.h
- plugin/BackupManager.conf.in
- plugin/CMakeLists.txt
- Tests/L1Tests/tests/test_BackupManager.cpp:
    - BackupProviderMock
    - BackupManagerTest
    - BackupManagerTestProvider
    - BackupManagerPathTest
- Tests/L2Tests/tests/BackupManager_L2Test.cpp:
    - BackupManager_L2Test

---

## Open Queries
- `Backup.md` says callsign `org.rdk.Backup` and locator `libWPEFrameworkBackup.so`. Code, conf and L2 tests use `org.rdk.BackupManager`. This spec follows the code. Should `Backup.md` be regenerated?
- The `Backup.md` request examples use flat params, but its parameter table nests them under `params.context`. Which is the real wire format?
- The full `scenario` enum lives in `entservices-apis` (`IBackup.h`) and is not visible here. Is `HOSPITALITY_RESET` the only value, and do providers or the manager treat it specially?
- Restore and Delete do not check that the path exists or is writable, and do not create it. Only Backup does. Is that intended?
- An explicitly supplied default path skips `isValidBackupPath`. Is that intended?
- Providers are called with the admin lock held, so a provider that calls back into BackupManager, or a slow provider, could block other requests and provider (de)registration. Is that acceptable?
- Delete stops at the first failure while Backup and Restore continue. Is the asymmetry intentional?
- No sequencing or timeout is defined for providers. Does any provider-ordering guarantee exist?
- `lock` in Covered Code is the scoped `Core::SafeSyncType<Core::CriticalSection>` admin-lock guard used by the destructor, `BackupSettings`, `RestoreSettings`, `DeleteBackup`, `PluginActivated` and `PluginDeactivated`. The coverage script reports it as a method only because of its call-style declaration.
- No performance targets (provider latency, overall request time) or benchmarks exist. What should they be?
- Compatibility guarantees for new `scenario` values or new `BackupContext` fields are not documented.

## References
- `Backup.md` (generated API documentation)
- `CHANGELOG.md` and `plugin/CHANGELOG.md`
- `Tests/README.md`
- https://github.com/rdkcentral/entservices-apis (`apis/Backup/IBackup.h`)
- `.github/instructions/*.instructions.md` (plugin coding rules)

## Change History
- 2026-12-24 - openspec-explore - Initial spec derived from the current source, tests and docs.
- 2026-12-24 - openspec-templater - Restructured to match spec template.
