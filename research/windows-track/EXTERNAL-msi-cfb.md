# External research: MS-CFB and Windows Installer (MSI) format for C2O

Read 2026-12-01 by a Haiku research agent.

Scope: Microsoft public docs only (learn.microsoft.com Open Specifications and Windows Installer reference). No reimplementation source was opened (no Wine, msitools, msi crate, LessMsi, ReactOS). Non-Microsoft write-ups appear only where I opened them. Every fact carries the URL I read. Unconfirmed items are marked UNVERIFIED. Inferences are marked INFERENCE.

Licence note: MS-CFB and MS-OLEPS carry the Microsoft Open Specifications IP notice (copies may be made to build implementations; Open Specifications Promise / Community Promise may apply). Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/ (IP notice). I did not review the full promise terms (UNVERIFIED).

---

## 1. [MS-CFB] Compound File Binary File Format

### 1.1 Revision
- Latest revision in the published-version table: **13.0, Major, 10/26/2026**. Previous: 12.0 (4/23/2024), 11.0 (6/25/2021). Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/
- Pages read show updated_at 2026-10-26.
- I did not diff 13.0 against 12.0 (UNVERIFIED what changed).

### 1.2 Header (section 2.2)
Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/05060311-bfce-4b12-874d-71fd4ce63aea (updated 2026-10-26)

Header MUST be at file offset 0.

| Field | Size | Required value / meaning |
|---|---|---|
| Header Signature | 8 | MUST be D0 CF 11 E0 A1 B1 1A E1 |
| Header CLSID | 16 | MUST be all zero (reserved) |
| Minor Version | 2 | SHOULD be 0x003E when major is 3 or 4 |
| Major Version | 2 | MUST be 0x0003 (v3) or 0x0004 (v4) |
| Byte Order | 2 | MUST be 0xFFFE (little-endian) |
| Sector Shift | 2 | v3: MUST be 0x0009 (512 B). v4: MUST be 0x000C (4096 B) |
| Mini Sector Shift | 2 | MUST be 0x0006 (64 B mini sectors) |
| Reserved | 6 | MUST be zero |
| Number of Directory Sectors | 4 | v3: MUST be 0 |
| Number of FAT Sectors | 4 | count |
| First Directory Sector Location | 4 | start of directory stream |
| Transaction Signature Number | 4 | sequence counter, MUST be zero if transactions not implemented |
| Mini Stream Cutoff Size | 4 | MUST be 0x00001000 (4096). Streams >= cutoff use the FAT |
| First Mini FAT Sector Location | 4 | start of mini FAT |
| Number of Mini FAT Sectors | 4 | count |
| First DIFAT Sector Location | 4 | start of DIFAT chain |
| Number of DIFAT Sectors | 4 | count |
| DIFAT | 436 | first 109 FAT sector numbers; for v4 the rest of the 4096 B sector MUST be zero |

- Sector N starts at byte (N + 1) x Sector Size. Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/30e1013a-a0ff-4404-9ccf-d75d835ff404
- All integers and UTF-16 characters are little-endian, except inside user-defined stream data. Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/28488197-8193-49d7-84d8-dfd692418ccd

### 1.3 Special sector values
Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/9d33df18-7aee-4065-9121-4eabe41c29d4 (updated 2026-10-26)

| Name | Value | Meaning |
|---|---|---|
| REGSECT | 0x00000000 - 0xFFFFFFF9 | regular sector |
| MAXREGSECT | 0xFFFFFFFA | highest regular sector number |
| (reserved) | 0xFFFFFFFB | MUST NOT be used |
| DIFSECT | 0xFFFFFFFC | DIFAT sector |
| FATSECT | 0xFFFFFFFD | FAT sector |
| ENDOFCHAIN | 0xFFFFFFFE | end of chain |
| FREESECT | 0xFFFFFFFF | unallocated |

- The FAT page prose prints DIFSECT as 0xFFFFFFC (one F short). The table on the Sector Numbers page says 0xFFFFFFFC. Use 0xFFFFFFFC. Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/30e1013a-a0ff-4404-9ccf-d75d835ff404
- FAT entries past end of file MUST be FREESECT; file size follows the last non-free FAT entry. Source: FAT page above.

### 1.4 Directory entry (128 bytes)
Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/60fe8611-66c3-496b-b70d-a504c94c9ace (updated 2026-10-26)

In field order:
- Name: 64 bytes, UTF-16, null-terminated. Max 32 code points including terminator. Illegal: `/` `\` `:` `!`.
- Name Length: 2 bytes, byte length including terminator, even, max 64.
- Object Type: 1 byte. 0x00 unallocated, 0x01 storage, 0x02 stream, 0x05 root. Others invalid.
- Color Flag: 1 byte. 0x00 red, 0x01 black. Others invalid.
- Left Sibling ID, Right Sibling ID, Child ID: 4 bytes each. NOSTREAM (0xFFFFFFFF) when empty. Child is always NOSTREAM for streams.
- CLSID: 16 bytes. Zero for streams; zero is valid for storages.
- State Bits: 4 bytes. Zero for streams (SHOULD).
- Creation Time, Modified Time: 8 bytes FILETIME (UTC). Zero for streams. Root: modified time MAY be zero.
- Starting Sector Location: 4 bytes. Stream: first sector. Root: first sector of mini stream. Storage: zero.
- Stream Size: 8 bytes. Stream: data size. Root: mini stream size. Storage: zero. In v3 the value MUST be <= 0x80000000; parsers should ignore the high 32 bits.

- Entries per sector: 4 (v3, 512 B); 32 (v4, 4096 B). Stream IDs 0 to 0xFFFFFFFA valid.
- Entry 0 is the root storage. The format has no name representation for the root. Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/bc33425a-fbb9-4f73-911f-2662c7a14060 (Overview, updated 2026-10-26)

### 1.5 Red-black tree ordering of sibling names
Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/d30e462c-5f8a-435b-9c4c-cc0b9ea89956 (updated 2026-10-26)

- Root storage MUST be black. No two consecutive reds.
- Left sibling MUST be less than right sibling:
  1. Shorter name (Name Length field) is less.
  2. Same length: compare UTF-16 code points in order, each uppercased by the Unicode simple case mapping, then compare the uppercased values numerically.
  3. Surrogates are never uppercased.
  4. Implementations may use a later Unicode version's uppercase mapping.
- Sibling names MUST be unique under this order. Lookup (except root) is case-insensitive under the same mapping.

### 1.6 Validation rules the spec imposes
Collected from the pages above.
- Header: signature, byte order 0xFFFE, sector shift 9 (v3) or 12 (v4), mini shift 6, mini cutoff 0x1000, zero reserved and CLSID. v3 Number of Directory Sectors = 0.
- Chains: all chain sector numbers <= MAXREGSECT; last next pointer = ENDOFCHAIN; no sector in two chains; no cycles; actual length MUST match the declared size. Source: Sector Numbers page.
- Directory: type in {0,1,2,5}; color in {0,1}; name length matches name, even, <= 64; entry 0 is root. Source: Directory Entry page.
- Red-black invariants (1.5) MUST hold. Source: Red-Black page.
- Streams >= 4096 bytes MUST live in FAT sectors, not the mini stream. Source: Header page.
- Range lock sector at file offset 0x7FFFFFFF; sectors may sit at any sector-aligned offset except header and range lock. Source: Sector Numbers page.
- Mini FAT: same structure as the FAT, 64-byte mini sectors inside the mini stream. Source: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/28488197-8193-49d7-84d8-dfd692418ccd
- Behaviour on values outside these MUSTs is not specified.

### 1.7 Gaps in MS-CFB
- Not opened: DIFAT and mini-FAT detail pages (2.4, 2.5 pages). UNVERIFIED beyond the header table.
- Whether MSI packages use v3 or v4 is not stated in the pages I read. UNVERIFIED for MSI.

---

## 2. Windows Installer database

### 2.1 Standard tables
Source: https://learn.microsoft.com/en-us/windows/win32/msi/database-tables (ms.date 2018-05-31; updated 2025-03-11)

Full list has about 100 entries. Those relevant to C2O: ActionText, AdminExecuteSequence, AdminUISequence, AdvtExecuteSequence, AdvtUISequence (installer does not use; keep empty), AppSearch, Binary, BindImage, CCPSearch, CheckBox, Class, Component, Condition, Control, CreateFolder, CustomAction, Dialog, Directory, Environment, Error, Extension, Feature, FeatureComponents, File, Font, Icon, IniFile, InstallExecuteSequence, InstallUISequence, LaunchCondition, ListBox, Media, MIME, MoveFile, MsiFileHash ("stores a 128-bit hash of source files"), Patch, Property, ProgId, Registry, RemoveFile, RemoveIniFile, RemoveRegistry, Shortcut, Signature, TextStyle, TypeLib, UIText, Upgrade, Verb, plus system tables _Validation, _Columns, _Streams, _Storages, _Tables, _TransformView.
- The table is named RemoveFile (singular). The action is RemoveFiles.

### 2.2 Column data types
Source: https://learn.microsoft.com/en-us/windows/win32/msi/column-data-types (updated 2025-03-11)

Types: Text, UpperCase, LowerCase, Integer, DoubleInteger, Time/Date, Identifier, Property, Filename, WildCardFilename, Path, Paths, AnyPath, DefaultDir, RegPath, Formatted, FormattedSDDLText, Template, Condition, GUID, Version, Language, Binary, CustomSource, Cabinet, Shortcut.
- Per-type byte sizes: UNVERIFIED (each type has its own page, not opened).
- Text archive letters: s/S string, l/L localizable string, v/V binary, i/I integer; lowercase = not nullable, uppercase = nullable; i2/i4 are short and long integers. Source: https://learn.microsoft.com/en-us/windows/win32/msi/archive-file-format (updated 2025-03-11)

### 2.3 Directory table
Source: https://learn.microsoft.com/en-us/windows/win32/msi/directory-table (updated 2025-03-11)
- Columns: Directory (Identifier, key), Directory_Parent (nullable), DefaultDir (not null).
- Exactly one root target row: Directory = TARGETDIR. Its DefaultDir = SourceDir (root source). If TARGETDIR is undefined, ROOTDRIVE resolves the path.
- Null or self-referencing Directory_Parent marks a root.
- DefaultDir: `target:source` with a colon; `.` means same folder (no subfolder) for non-root rows; `short|long` name pairs allowed.
- A Directory key that is a property name resolves to that property's value when set; otherwise it is a subfolder of the parent.
- Short names used when SHORTFILENAMES is set or the volume lacks long names.
- Resolution happens in CostFinalize.

### 2.4 Component table and KeyPath
Source: https://learn.microsoft.com/en-us/windows/win32/msi/component-table (updated 2025-04-15)
- Columns: Component (key), ComponentId (GUID, nullable), Directory_ (not null), Attributes (Integer, not null), Condition (nullable), KeyPath (nullable).
- Null ComponentId: not registered, cannot be removed or repaired by the installer.
- ComponentId letters MUST be uppercase.
- Attributes bits: LocalOnly 0x0000; SourceOnly 0x0001; Optional 0x0002; RegistryKeyPath 0x0004; SharedDllRefCount 0x0008; Permanent 0x0010; ODBCDataSource 0x0020; Transitive 0x0040; NeverOverwrite 0x0080; 64bit 0x0100; DisableRegistryReflection 0x0200; UninstallOnSupersedence 0x0400; Shared 0x0800.
- KeyPath: key into File, Registry or ODBCDataSource depending on bits. Null = Directory_ folder is the key path. Two components cannot share a key path.
- Empty-folder components need a CreateFolder row (installer-created empty folders are removed).
- Condition is evaluated in CostFinalize; later changes need MsiSetComponentState or a DoAction.
- Protected files (WRP/WFP) must be the KeyPath; avoid them.
- No Arm64-specific component attribute is listed on this page (UNVERIFIED that none exists elsewhere).

### 2.5 File and Media tables (Sequence, LastSequence, cabinets)
- File columns: File (key), Component_, FileName (Filename), FileSize (DoubleInteger), Version, Language, Attributes (Integer), Sequence (Integer, not null). Source: https://learn.microsoft.com/en-us/windows/win32/msi/file-table (updated 2025-03-11)
- File attribute bits: ReadOnly 0x1; Hidden 0x2; System 0x4; Vital 0x200; Checksum 0x400; PatchAdded 0x1000; Noncompressed 0x2000; Compressed 0x4000. Do not set both Noncompressed and Compressed.
- Sequence: position on media, >= 1; max 32767 files unless "Authoring a Large Package". Compressed files MUST keep cabinet order. Uncompressed files may share sequence numbers.
- Media columns: DiskId (key, >= 1), LastSequence (>= 0), DiskPrompt, Cabinet (Cabinet), VolumeLabel, Source (patch only). Source: https://learn.microsoft.com/en-us/windows/win32/msi/media-table (updated 2025-03-11)
- Mapping: a file with Sequence S is on the disk whose LastSequence is the smallest value greater than S (the File page's wording; each disk holds sequences above the previous LastSequence and up to its own). Sources: File table page, Media table page.
- Cabinet: blank = no cabinet. A leading `#` means the cabinet is an embedded stream in the database (the `#` is not part of the name). Source: Media table page, Remarks.
- Embedded cabinets cannot repair from the package; external cabinets are recommended for space. Source: Media table page.
- Word Count Summary value 2 or 3 means the cabinet source mode, cabinets in SourceDir. Source: Media table page.

### 2.6 Standard properties for folders
Source: https://learn.microsoft.com/en-us/windows/win32/msi/property-reference (updated 2025-03-11)
- SourceDir (root of source), TARGETDIR (root destination; in admin install, the copy location).
- Processor properties listed: Intel, Intel64 (Itanium), Msix64 (x64), Alpha (obsolete). No Arm64 property is listed on this page. UNVERIFIED whether a newer page adds one.
- System folders: ProgramFilesFolder (32-bit), ProgramFiles64Folder (64-bit), CommonFilesFolder, CommonFiles64Folder, SystemFolder, System64Folder, System16Folder, WindowsFolder, WindowsVolume, TempFolder, DesktopFolder, StartMenuFolder, ProgramMenuFolder, StartupFolder, AppDataFolder, LocalAppDataFolder, PersonalFolder, FontsFolder, TemplateFolder, SendToFolder, and others.
- ProgramFiles6432Folder: not on this page. UNVERIFIED.
- Required product properties: ProductCode, ProductName, ProductVersion, Manufacturer, ProductLanguage.
- Public properties: names with no lowercase letters may be set on the command line.

### 2.7 Formatted text
Source: https://learn.microsoft.com/en-us/windows/win32/msi/formatted (updated 2025-03-11)
- `[Property]` replaced by value; unknown name gives blank. `[[A]]` resolves inside out.
- `[%ENV]` environment variable.
- `[\x]` the single character x. `[\[]Bracket[\]]` gives `[Bracket]`.
- `{...}` with no property names is left as-is; with resolvable names the braces are dropped.
- `[~]` null character (REG_MULTI_SZ and Environment table).
- `[#filekey]` full file path; blank until CostInitialize, FileCost and CostFinalize have run. Source path if run from source, target path if local.
- `[$componentkey]` component install directory; same blanking rule.
- `[!filekey]` full SHORT path; valid only in Registry and IniFile Value columns; elsewhere same as `[#filekey]`.
- Unmatched `[` or `{` stay in the text.

### 2.8 Condition syntax
Source: https://learn.microsoft.com/en-us/windows/win32/msi/conditional-statement-syntax (updated 2025-04-15)
- Prefixes: none = property; `%` env var; `$` component action state; `?` component installed state; `&` feature action state; `!` feature installed state.
- Symbol names and values are case-sensitive; operators and env var names are not. `~` before a string operator = case-insensitive.
- String literals in double quotes; no escape for quotes inside literals.
- Missing property = empty string. No floats, no arithmetic operators.
- Comparisons: = <> > >= < <=. String: >< contains, << starts with, >> ends with. Integer bit ops: >< any common bit, << high 16 bits equal, >> low 16 bits equal.
- Logical precedence high to low: NOT, AND, OR, XOR, EQV, IMP.
- Integer vs non-integer string: False, except <> which is True.
- Feature and component states are set by MsiSetInstallLevel or CostFinalize. Values: -1 unknown, 1 advertised, 2 absent, 3 local, 4 source.
- Version values cannot be compared directly; search and set a property instead.

---

## 3. Sequence tables and standard actions

### 3.1 How sequences run
Sources: https://learn.microsoft.com/en-us/windows/win32/msi/action-execution-order and https://learn.microsoft.com/en-us/windows/win32/msi/using-a-sequence-table (both updated 2025-03-11)
- Simple install: INSTALL runs InstallUISequence (if UI) then InstallExecuteSequence.
- Admin: ADMIN runs AdminUISequence then AdminExecuteSequence. Advertise: AdvtExecuteSequence.
- Execution is linear by Sequence number. False Condition = skipped. Blank or true = run.
- Standard actions with no fixed slot (ForceReboot, ValidateProductID, InstallExecute) take multiples of ten. Custom actions take numbers that are not multiples of ten.

### 3.2 Suggested InstallExecuteSequence
Source: https://learn.microsoft.com/en-us/windows/win32/msi/suggested-installexecutesequence (updated 2025-04-15)

| Action | Condition | Seq |
|---|---|---|
| LaunchConditions | | 100 |
| AppSearch | | 400 |
| CCPSearch | NOT Installed | 500 |
| RMCCPSearch | NOT Installed | 600 |
| ValidateProductID | | 700 |
| CostInitialize | | 800 |
| FileCost | | 900 |
| CostFinalize | | 1000 |
| SetODBCFolders | | 1100 |
| InstallValidate | | 1400 |
| InstallInitialize | | 1500 |
| AllocateRegistrySpace | NOT Installed | 1550 |
| ProcessComponents | | 1600 |
| UnpublishComponents / UnpublishFeatures | | 1700 / 1800 |
| StopServices / DeleteServices | VersionNT | 1900 / 2000 |
| Uninstall block (UnregisterComPlus ... UnregisterMIMEInfo) | | 2100 to 3000 |
| RemoveIniValues, RemoveShortcuts, RemoveEnvironmentStrings, RemoveDuplicateFiles | | 3100 to 3400 |
| RemoveFiles, RemoveFolders, CreateFolders, MoveFiles | | 3500, 3600, 3700, 3800 |
| InstallFiles | | 4000 |
| PatchFiles, DuplicateFiles, BindImage | | 4090, 4210, 4300 |
| CreateShortcuts | | 4500 |
| RegisterClassInfo, RegisterExtensionInfo, RegisterProgIdInfo, RegisterMIMEInfo | | 4600, 4700, 4800, 4900 |
| WriteRegistryValues, WriteIniValues, WriteEnvironmentStrings | | 5000, 5100, 5200 |
| RegisterFonts, InstallODBC, RegisterTypeLibraries, SelfRegModules, RegisterComPlus | | 5300 to 5700 |
| InstallServices / StartServices | VersionNT | 5800 / 5900 |
| RegisterUser | | 6000 |
| RegisterProduct | | 6100 |
| PublishComponents, PublishFeatures, PublishProduct | | 6200, 6300, 6400 |
| InstallFinalize | | 6600 |

- FindRelatedProducts, InstallExecute and ForceReboot are not on this suggested page. FindRelatedProducts appears in the Standard Actions reference only (https://learn.microsoft.com/en-us/windows/win32/msi/standard-actions-reference). UNVERIFIED slot.

### 3.3 One-line action descriptions
Source: https://learn.microsoft.com/en-us/windows/win32/msi/standard-actions-reference (updated 2025-04-15)
- LaunchConditions: evaluates LaunchCondition rows; all must be True.
- AppSearch: searches for previous versions and upgrades.
- CostInitialize / FileCost / CostFinalize: start, initialize disk cost, and end costing.
- ValidateProductID: sets ProductID.
- InstallValidate: checks volumes with costs have enough space.
- InstallInitialize: marks the beginning of a transaction.
- ProcessComponents: registers components, key paths and clients.
- RemoveFiles: removes files installed by InstallFiles.
- InstallFiles: copies files from source to destination.
- WriteRegistryValues: sets registry information.
- CreateShortcuts: creates shortcuts.
- RegisterUser: registers user information.
- RegisterProduct: registers product info and stores the database locally.
- PublishFeatures: writes feature state to the registry.
- PublishProduct: publishes product info to the system.
- InstallFinalize: runs the script since start or last InstallFinalize; marks the end of a transaction.

### 3.4 What a minimal per-machine installer can skip (INFERENCE)
Microsoft does not state these; they follow from the descriptions above.
- Skippable when the matching table is empty: LaunchConditions, AppSearch, CCPSearch, RMCCPSearch, WriteRegistryValues, CreateShortcuts, CreateFolders, AllocateRegistrySpace, the service actions, font/typelib/self-reg actions, BindImage, PatchFiles, DuplicateFiles, MoveFiles, ValidateProductID and InstallValidate (if no space rule is needed).
- Keep for any install with a File table: CostInitialize, FileCost, CostFinalize, InstallInitialize, ProcessComponents, InstallFiles, InstallFinalize.
- Keep for an MSI that uninstalls and repairs cleanly: RegisterProduct, PublishProduct, PublishFeatures, RegisterUser. A null ComponentId already blocks removal and repair (component page).
- Whether the InstallInitialize/InstallFinalize pair must be strictly paired: UNVERIFIED as a requirement (the page only says each marks a transaction edge).

---

## 4. Custom actions

### 4.1 Type numbers
Source: https://learn.microsoft.com/en-us/windows/win32/msi/summary-list-of-all-custom-action-types (ms.date 2018-05-31; updated 2025-04-15)

| Type | Meaning | Source | Target |
|---|---|---|---|
| 1 | DLL in a Binary table stream | Binary key | DLL entry point |
| 2 | EXE in a Binary stream | Binary key | command line |
| 5 | JScript file in Binary stream | Binary key | optional function |
| 6 | VBScript file in Binary stream | Binary key | optional function |
| 17 | DLL installed with the product | File key | entry point |
| 18 | EXE installed with the product | File key | command line |
| 19 | Show error and fail | blank | formatted text or Error table index |
| 21 / 22 | JScript / VBScript file installed with product | File key | optional function |
| 34 | EXE referenced by directory | Directory key (working dir) | formatted full path plus args |
| 35 | Set directory from formatted text | Directory key | formatted text |
| 37 / 38 | JScript / VBScript text in this table | blank | script code |
| 50 | EXE path from a property | property name | command line |
| 51 | Set property from formatted text | property name | formatted text |
| 53 / 54 | JScript / VBScript text from a property | property name | optional function |
| 7, 23, 39 | concurrent installations (not opened) | | |

- Type 226 is not in the Microsoft list. Arithmetic: 34 + 0x40 (Continue) + 0x80 (Async) = 226. INFERENCE from the flag table; not a documented constant.
- Type 1 (https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-type-1, ms.date 2018-05-31): DLL is copied from the binary stream to a temp file. Entry point gets one MSIHANDLE (session handle). Export name must match; if not exported by .DEF or /EXPORT the name may be decorated (leading underscore and "@4"). Function must be __stdcall. Session handle may not exist during deferred execution.
- Type 1 return-value list: https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-return-values (linked, NOT opened, UNVERIFIED).

### 4.2 Flag bits (added to Type)
Return processing: https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-return-processing-options (updated 2025-03-11)
- 0x0000: synchronous; fails if exit code is not 0 unless Continue is set.
- 0x0040 Continue: synchronous; ignore exit code.
- 0x0080 Async: asynchronous, checked at end of sequence. Not with concurrent installs, rollback or script actions.
- 0x00C0 Async + Continue: no wait; EXE type only.

In-script: https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-in-script-execution-options (updated 2025-03-11). InScript 0x0400 must be included.
- 0x0400 deferred.
- 0x0500 = InScript + Rollback (0x0100). 0x0600 = InScript + Commit (0x0200).
- 0x0C00 = InScript + NoImpersonate (0x0800). 0x0D00 with Rollback; 0x0E00 with Commit.
- TSAware (0x4000) + InScript = 0x4400 (decimal 17408), with Rollback 0x4500 (17664), with Commit 0x4600 (17920). Impersonates on per-machine installs on Terminal Server. No effect with NoImpersonate.
- msidbCustomActionTypeHideTarget: named on the security page; numeric value NOT fetched (UNVERIFIED). Hides the target from the log.

### 4.3 Calling a DLL custom action
- Entry point receives one MSIHANDLE (see 4.1).
- MsiGetProperty(hInstall, name, buf, &cch): pass "" first, read ERROR_MORE_DATA (cch = required TCHARs without terminator), add 1, allocate, call again. Do not pass NULL. Source: https://learn.microsoft.com/en-us/windows/win32/api/msiquery/nf-msiquery-msigetpropertya (ms.date 2018-12-05; updated 2025-07-01)
- MsiSetProperty: an empty string clears the value (sets Null). Source: https://learn.microsoft.com/en-us/windows/win32/msi/getting-and-setting-properties (updated 2025-03-11)
- MsiProcessMessage(hInstall, INSTALLMESSAGE type, hRecord) returns int. For FATALEXIT, ERROR, WARNING and USER, if field 0 is not set, field 1 MUST be the error code (Error table number), and the message is formatted from the Error table. A CA that calls it must handle user cancel and return ERROR_INSTALL_USEREXIT. Progress records: field 1 = 0 total ticks, 1 info, 2 increment, 3 add ticks. Source: https://learn.microsoft.com/en-us/windows/desktop/api/Msiquery/nf-msiquery-msiprocessmessage (ms.date 2018-12-05; updated 2025-07-01)
- Return value of a failing DLL CA: ERROR_INSTALL_FAILURE (sample on the security page). Full list UNVERIFIED.
- Immediate-to-deferred handoff: immediate CA calls MsiSetProperty(hInstall, "<deferred CA>", data), then MsiDoAction, then clears the property. Source: https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-security (sample)
- A deferred CA cannot see the session handle or normal properties; data comes in via the CustomActionData route the security page describes. The exact property contract is UNVERIFIED on an opened page.

### 4.4 Security
Source: https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-security (updated 2025-03-11)
- Custom actions run with user privileges by default; may be elevated for managed apps installed with admin rights or by policy.
- NoImpersonate applies only to deferred actions.
- Can run as system with no user context, or on Terminal Server without TSAware.
- Keep secrets out of the log: MsiHiddenProperties and msidbCustomActionTypeHideTarget.
- Clear CustomActionData after the deferred call.
- Script actions that expand properties: guard against script injection; script text may be logged in clear text.
- Secure-authoring guide https://learn.microsoft.com/en-us/windows/win32/msi/guidelines-for-securing-custom-actions: linked, NOT opened.

---

## 5. Is the physical storage of MSI tables documented by Microsoft?

**Answer: No. Not in Microsoft docs.** Neither the table stream layout, the _StringPool / _StringData streams, the stream-name encoding, nor the column packing is on learn.microsoft.com in the pages I read. I searched the MS-CFB and MS-OLEPS index pages and the Windows Installer reference. I did not open MS-OSHARED or the Office file-format specs.

What Microsoft does document (opened):
- One shared string pool for all database strings, with reference counts, checked by the MsiInfo tool. The pool is not described at byte level. Source: https://learn.microsoft.com/en-us/windows/win32/msi/string-pool-validation (updated 2025-03-11)
- Stream names for binary data are built from the table name and primary-key values joined with a period. OLE limit 31 characters (+ null); the installer's compression can expand this to 62 depending on characters; double-byte characters count as 2. Source: https://learn.microsoft.com/en-us/windows/win32/msi/ole-limitations-on-streams (updated 2025-03-11). This is the only naming rule Microsoft states for installation-database streams, and it does not describe the encoding of table stream names.
- Text archive (.idt) format, fully documented: https://learn.microsoft.com/en-us/windows/win32/msi/archive-file-format (updated 2025-03-11). It is the public spec for table content, not for the on-disk form. Useful as a test oracle.
- _Streams, _Storages, _Tables, _Columns and _Validation are documented as logical tables, not as stream-name rules.

Non-Microsoft write-up opened:
- Rob Mensching, "Inside the MSI file format", 2003-11-25: https://robmensching.com/blog/posts/2003/11/25/inside-the-msi-file-format/. Says each table is a stream; one stream holds every unique string and a string column stores an integer offset; structured-storage stream names are limited to about 63 characters. No refcounts, no summary stream, no 0x4840, no encoding. Licence not checked (UNVERIFIED). Old; use as a pointer only.

Leads seen only in search snippets (NOT opened; UNVERIFIED; not cited as facts):
- Snippets pointed at reimplementation sources (docs.rs msi crate, msitools, Wine, ReactOS, LessMsi) and claimed: table stream names carry a 0x4840 prefix; names pack into 0x3800 to 0x4840 with 6-bit symbols; the pool streams are named _StringPool and _StringData. These came from code, which the brief excludes. Do not copy them. For a clean-room path: derive from real .msi files produced by Microsoft tools plus the .idt spec, and record the method in C2O's own notes.
- Forensic and tool pages (easyextract.online, whatisfileextension.com, file-extension.info, deepwiki rust-msi, mgeeky "MSI Shenanigans Part 1"): snippet only. mgeeky fetch failed (connection reset). Not cited.

Recommendation: treat MS-CFB (section 1) as fully specified. Treat the MSI table layer as undocumented by Microsoft.

---

## 6. Summary Information stream and MS-OLEPS

### 6.1 MSI summary properties
Source: https://learn.microsoft.com/en-us/windows/win32/msi/summary-information-stream-property-set (updated 2025-03-11)

| Property | PID | Type |
|---|---|---|
| PID_CODEPAGE | 1 | VT_I2 |
| PID_TITLE | 2 | VT_LPSTR |
| PID_SUBJECT | 3 | VT_LPSTR |
| PID_AUTHOR | 4 | VT_LPSTR |
| PID_KEYWORDS | 5 | VT_LPSTR |
| PID_COMMENTS | 6 | VT_LPSTR |
| PID_TEMPLATE | 7 | VT_LPSTR |
| PID_LASTAUTHOR | 8 | VT_LPSTR |
| PID_REVNUMBER | 9 | VT_LPSTR |
| PID_LASTPRINTED | 11 | VT_FILETIME |
| PID_CREATE_DTM | 12 | VT_FILETIME |
| PID_LASTSAVE_DTM | 13 | VT_FILETIME |
| PID_PAGECOUNT | 14 | VT_I4 |
| PID_WORDCOUNT | 15 | VT_I4 |
| PID_CHARCOUNT | 16 | VT_I4 |
| PID_APPNAME | 18 | VT_LPSTR |
| PID_SECURITY | 19 | VT_I4 |

### 6.2 Template (PID 7): platform;language
Source: https://learn.microsoft.com/en-us/windows/win32/msi/template-summary (updated 2021-03-22)
- Syntax: `platform;lang[,lang...]`. Examples on the page include `x64;1033`, `Intel;1033`, `Intel64;1033`, `;1033`, `Intel;0`, `Arm;1033,2046`, `Arm;0`, `Arm64;1033,2046`, `Arm64;0`.
- **Arm64 is a valid platform string.** Page: "If this is a 64-bit Windows Installer package being run on an Arm64 platform, enter Arm64 in the Template Summary property."
- Arm is for Windows RT (32-bit ARM).
- Intel64 means Itanium; x64 means x64. Invalid: `Intel64,x64`, `Intel,x64`, `Intel,Intel64`.
- Empty platform = Intel assumed. Language 0 or empty = neutral.
- One language only in an installation database; only merge modules may list several.
- Alpha is not supported. If the current platform is not listed, the installer does not process the package.
- REQUIRED. Transforms: one language. Patches: product-code list.

### 6.3 PID_PAGECOUNT (14): minimum installer version
Source: https://learn.microsoft.com/en-us/windows/win32/msi/page-count-summary (updated 2021-03-22)
- Integer version: 200 = 2.0, 300 = 3.0, 301 = 3.1, 405 = 4.5, 500 = 5.0.
- 64-bit packages: 200 or greater.
- **64-bit packages on Arm64: 500 or greater.**
- Transform: greater of the two databases. Patch: Null. REQUIRED for installation packages.

### 6.4 PID_WORDCOUNT (15): source flags (installation packages)
Source: https://learn.microsoft.com/en-us/windows/win32/msi/word-count-summary (updated 2025-07-12)
- Bit 0 (1): 0 long file names, 1 short file names.
- Bit 1 (2): 0 uncompressed, 2 compressed.
- Bit 2 (4): 0 original media, 4 administrative image.
- Bit 3 (8): 0 elevation may be needed, 8 elevation not required (Windows Installer 4.0+ / Vista+).
- Combined: 0 original long; 1 original short; 2 compressed long; 3 compressed short; 4 admin long; 5 admin short; 8 no elevation needed (use with packages built to skip the UAC dialog).
- If bit 1 is set, only root-level files install. For a mixed package, leave bit 1 clear and set msidbFileAttributesCompressed (16384) on each cabinet file.
- Transform: Null. Patch: minimum installer version (1 default; 2 to 5 = 1.2 to 3.1).
- REQUIRED.

### 6.5 Summary stream container (MS-OLEPS)
- Overview: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-oleps/bf7aeae8-c47a-4939-9f45-700158dac3bc (published rev 9.0, 4/23/2024; updated 2024-10-30)
- PropertySetStream: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-oleps/6e65d6fa-6044-4e23-ae71-d65d1e3b1249 (updated 2024-04-23)
  - ByteOrder MUST be 0xFFFE. Version MUST be 0x0000 or 0x0001 (0x0001 only if version-1 features are used; SHOULD be 0x0000 otherwise). SystemIdentifier SHOULD be ignored. CLSID: GUID_NULL by default. NumPropertySets MUST be 1 or 2. FMTID0 + Offset0; optional FMTID1 + Offset1 (only for 2 sets). Padding MUST be zeros and ignored.
  - Size limit: MUST be at least 262,144 bytes; SHOULD be 2,097,152 for interop.
- PropertySet: https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-oleps/aefcbddf-f299-4f5e-a9da-65ce4ca55075 (updated 2024-04-23)
  - Size MUST be the total byte size. NumProperties. PropertyIdentifierAndOffset entries MUST be sorted by increasing Offset. Values are TypedPropertyValue, or Dictionary for PID 0.
- UNVERIFIED (sections not opened): TypedPropertyValue padding and alignment, the CodePage (PID 1) rule for VT_LPSTR encoding, and the exact summary-stream name bytes (the MSI overview's \x05 prefix is not confirmed on an opened page).

---

## 7. Gotchas and surprises
- Arm64 package: Template Summary `Arm64;<lang>` (confirmed) and PID_PAGECOUNT >= 500 (confirmed). Both are easy to miss.
- The processor-property list has no Arm64 entry. Do not assume an Arm64 property exists (UNVERIFIED for newer docs).
- MS-CFB 13.0 is dated 10/26/2026. Check implementation against 13.0 text.
- DIFSECT: use 0xFFFFFFFC (FAT page prose has a typo).
- CFB names cannot contain `/ \ : !`. Any name encoding must avoid these, and the Microsoft pages do not give the encoding (section 5).
- OLE stream names are short (31 characters; 62 after compression). Plan long table or key names.
- Header holds 109 DIFAT entries; more FAT sectors need DIFAT sectors (header page).
- MsiGetProperty: do not pass NULL to size the buffer; pass "" and read ERROR_MORE_DATA.
- Type 226 is not documented; it is 34 + Continue + Async (arithmetic).
- Word Count bit 0 inverted from intuition: 0 = long names, 1 = short.
- NoImpersonate only on deferred actions (security page).

## 8. Unverified (summary)
- Byte layout of _StringPool, _StringData, table streams, column packing: not in Microsoft docs.
- Table stream-name encoding (0x3800 range, 0x4840 prefix): not in Microsoft docs. Only code and snippets mention it; not opened, not cited.
- \x05SummaryInformation stream name bytes: not confirmed on an opened page.
- Whether MSI uses CFB v3 or v4: not stated in the pages read.
- msidbCustomActionTypeHideTarget numeric value: not fetched.
- custom-action-return-values, guidelines-for-securing-custom-actions, code-page-handling: linked, not opened.
- MS-OLEPS TypedPropertyValue, PropertyIdentifierAndOffset, CodePage rules: not opened.
- ProgramFiles6432Folder and any Arm64 processor property: not on the pages read.
- FindRelatedProducts sequence slot: not on the suggested page.
- Section 3.4 skip list and section 4.1 Type 226 arithmetic: INFERENCE.
- MS-CFB 13.0 vs 12.0 differences: not checked.
- Open Specifications Promise terms: not reviewed.

## Sources

| Title | URL | Page date (as shown) | What it gave |
|---|---|---|---|
| [MS-CFB] index and revision table | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/ | published 10/26/2026, rev 13.0; IP notice | Latest revision, history, licence notice |
| [MS-CFB] Overview | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/bc33425a-fbb9-4f73-911f-2662c7a14060 | updated 2026-10-26 | Hierarchy, root has no name, sector model |
| [MS-CFB] 2.2 Compound File Header | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/05060311-bfce-4b12-874d-71fd4ce63aea | updated 2026-10-26 | All header fields and required values |
| [MS-CFB] Structures | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/28488197-8193-49d7-84d8-dfd692418ccd | updated 2026-10-26 | FAT, mini FAT, directory roles; little-endian rule |
| [MS-CFB] Compound File FAT Sectors | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/30e1013a-a0ff-4404-9ccf-d75d835ff404 | updated 2026-10-26 | FAT rules, FREESECT past EOF, offset formula, DIFSECT typo |
| [MS-CFB] Compound File Sector Numbers and Types | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/9d33df18-7aee-4065-9121-4eabe41c29d4 | updated 2026-10-26 | Special sector values, sector types, chain MUSTs, range lock |
| [MS-CFB] Compound File Directory Entry | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/60fe8611-66c3-496b-b70d-a504c94c9ace | updated 2026-10-26 | 128-byte entry, name rules, type/color, size rule |
| [MS-CFB] Red-Black Tree | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/d30e462c-5f8a-435b-9c4c-cc0b9ea89956 | updated 2026-10-26 | Sibling ordering and colour invariants |
| [MS-CFB] Glossary | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/59ccb2ef-1ce5-41e3-bc30-075dea759d0a | updated 2026-10-26 | Term definitions (read, not cited for rules) |
| [MS-OLEPS] Overview | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-oleps/bf7aeae8-c47a-4939-9f45-700158dac3bc | rev 9.0 4/23/2024; updated 2024-10-30 | Revision and scope |
| [MS-OLEPS] PropertySetStream | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-oleps/6e65d6fa-6044-4e23-ae71-d65d1e3b1249 | updated 2024-04-23 | Stream header, FMTIDs, offsets, 0xFFFE, size limits |
| [MS-OLEPS] PropertySet | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-oleps/aefcbddf-f299-4f5e-a9da-65ce4ca55075 | updated 2024-04-23 | Size, NumProperties, offset ordering |
| Database Tables | https://learn.microsoft.com/en-us/windows/win32/msi/database-tables | ms.date 2018-05-31; updated 2025-03-11 | Standard table list |
| Column Data Types | https://learn.microsoft.com/en-us/windows/win32/msi/column-data-types | updated 2025-03-11 | Column type list |
| File Table | https://learn.microsoft.com/en-us/windows/win32/msi/file-table | updated 2025-03-11 | File columns, attribute bits, Sequence rules |
| Media Table | https://learn.microsoft.com/en-us/windows/win32/msi/media-table | updated 2025-03-11 | Media columns, LastSequence, '#' embedded cabinet |
| Component Table | https://learn.microsoft.com/en-us/windows/win32/msi/component-table | updated 2025-04-15 | Component columns, attribute bits, KeyPath |
| Directory Table | https://learn.microsoft.com/en-us/windows/win32/msi/directory-table | updated 2025-03-11 | Root rules, DefaultDir syntax, resolution timing |
| Formatted | https://learn.microsoft.com/en-us/windows/win32/msi/formatted | updated 2025-03-11 | Bracket and brace substitution rules |
| Conditional Statement Syntax | https://learn.microsoft.com/en-us/windows/win32/msi/conditional-statement-syntax | updated 2025-04-15 | Operators, prefixes, state values |
| Property Reference | https://learn.microsoft.com/en-us/windows/win32/msi/property-reference | updated 2025-03-11 | System folder properties, required properties, processor list |
| Action Execution Order | https://learn.microsoft.com/en-us/windows/win32/msi/action-execution-order | updated 2025-03-11 | Linear sequence execution per install mode |
| Using a Sequence Table | https://learn.microsoft.com/en-us/windows/win32/msi/using-a-sequence-table | updated 2025-03-11 | Multiples-of-ten rule; suggested-sequence links |
| Suggested InstallExecuteSequence | https://learn.microsoft.com/en-us/windows/win32/msi/suggested-installexecutesequence | updated 2025-04-15 | Suggested sequence numbers and conditions |
| Standard Actions Reference | https://learn.microsoft.com/en-us/windows/win32/msi/standard-actions-reference | updated 2025-04-15 | One-line action descriptions |
| Custom Action Types (summary) | https://learn.microsoft.com/en-us/windows/win32/msi/summary-list-of-all-custom-action-types | ms.date 2018-05-31; updated 2025-04-15 | Type numbers and sources/targets |
| Custom Action Type 1 | https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-type-1 | ms.date 2018-05-31; updated 2025-03-11 | DLL CA: stream copy, __stdcall, MSIHANDLE |
| Custom Action Return Processing Options | https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-return-processing-options | updated 2025-03-11 | Continue 0x40, Async 0x80 |
| Custom Action In-Script Execution Options | https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-in-script-execution-options | updated 2025-03-11 | InScript, Rollback, Commit, NoImpersonate, TSAware values |
| Custom Action Security | https://learn.microsoft.com/en-us/windows/win32/msi/custom-action-security | updated 2025-03-11 | Privileges, NoImpersonate scope, handoff sample |
| MsiGetPropertyA | https://learn.microsoft.com/en-us/windows/win32/api/msiquery/nf-msiquery-msigetpropertya | ms.date 2018-12-05; updated 2025-07-01 | Signature, ERROR_MORE_DATA buffer pattern |
| MsiProcessMessage | https://learn.microsoft.com/en-us/windows/desktop/api/Msiquery/nf-msiquery-msiprocessmessage | ms.date 2018-12-05; updated 2025-07-01 | Signature, message types, progress fields, cancel rule |
| Getting and Setting Properties | https://learn.microsoft.com/en-us/windows/win32/msi/getting-and-setting-properties | updated 2025-03-11 | Get/Set property, empty string clears |
| String-Pool Validation | https://learn.microsoft.com/en-us/windows/win32/msi/string-pool-validation | updated 2025-03-11 | Shared pool, refcounts, MsiInfo; no layout |
| OLE Limitations on Streams | https://learn.microsoft.com/en-us/windows/win32/msi/ole-limitations-on-streams | updated 2025-03-11 | Stream name length rules |
| Archive File Format (.idt) | https://learn.microsoft.com/en-us/windows/win32/msi/archive-file-format | updated 2025-03-11 | Text archive layout, column letters, control char translation |
| Summary Information Stream Property Set | https://learn.microsoft.com/en-us/windows/win32/msi/summary-information-stream-property-set | updated 2025-03-11 | Summary PID table |
| Template Summary property | https://learn.microsoft.com/en-us/windows/win32/msi/template-summary | updated 2021-03-22 | Platform strings incl. Arm64; language rules |
| Page Count Summary property | https://learn.microsoft.com/en-us/windows/win32/msi/page-count-summary | updated 2021-03-22 | Minimum version; Arm64 needs 500 or greater |
| Word Count Summary property | https://learn.microsoft.com/en-us/windows/win32/msi/word-count-summary | updated 2025-07-12 | Source-type bit field and values |
| Rob Mensching, "Inside the MSI file format" (non-Microsoft blog) | https://robmensching.com/blog/posts/2003/11/25/inside-the-msi-file-format/ | 2003-11-25 | Table-per-stream, shared string stream, stream-name length; no encoding. Licence not checked |
