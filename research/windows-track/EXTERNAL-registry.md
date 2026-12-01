# External research: Windows registry (C2O Windows track)

Read 2026-12-01 by a Haiku research agent

Scope: Microsoft public docs (learn.microsoft.com Win32 and WDK pages), plus community format notes. Wine and ReactOS source were NOT read. Anything not confirmed on a page I opened is marked UNVERIFIED. Page dates are the `ms.date` and `updated_at` values in each page's metadata.

## Q1. Win32 API surface and access masks

- The Win32 registry function index lists these functions: RegCloseKey, RegCreateKeyEx, RegDeleteKey, RegDeleteKeyEx, RegDeleteKeyValue, RegDeleteTree, RegDeleteValue, RegEnumKeyEx, RegEnumValue, RegFlushKey, RegGetValue, RegNotifyChangeKeyValue, RegOpenKeyEx, RegQueryInfoKey, RegQueryMultipleValues, RegQueryValueEx, RegRenameKey, RegSaveKey, RegSaveKeyEx, RegSetKeyValue, RegSetValueEx, RegLoadKey, RegUnLoadKey, RegReplaceKey, RegRestoreKey, RegConnectRegistry, RegCopyTree, RegOverridePredefKey, RegDisableReflectionKey, RegEnableReflectionKey, RegQueryReflectionKey, RegCreateKeyTransacted, RegOpenKeyTransacted, RegDeleteKeyTransacted, RegOpenCurrentUser, RegOpenUserClassesRoot, RegLoadMUIString, RegGetKeySecurity, RegSetKeySecurity, RegDisablePredefinedCache, RegDisablePredefinedCacheEx. (https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-functions, ms.date 2025-07-18)
- The same index says the old 16-bit-compatible functions are RegCreateKey, RegEnumKey, RegOpenKey, RegQueryValue, RegSetValue. (same URL)
- The index also lists the shell wrappers SHGetValue, SHSetValue, SHDeleteKey, SHCopyKey and others. (same URL)
- Index advice: open keys with minimum rights (KEY_READ or KEY_WRITE), not KEY_ALL_ACCESS or MAXIMUM_ALLOWED. Check return values: they are Win32 error codes (ERROR_SUCCESS), not HRESULTs. (same URL)
- Index pitfall: REG_SZ/REG_EXPAND_SZ data may lack its terminating null. Readers must null-terminate. (same URL)
- RegOpenKeyEx (ANSI page; the W variant is the same signature per the page's `req.unicode-ansi` field): signature `LSTATUS RegOpenKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD ulOptions, REGSAM samDesired, PHKEY phkResult)`. Key names are case-insensitive. Only ulOptions value documented is REG_OPTION_OPEN_LINK. If lpSubKey is NULL or "" and hKey is predefined, the call refreshes the predefined key and returns the same handle. It does not create keys. A key opened with KEY_READ can still create subkeys if the security descriptor allows it. RegSetValueEx needs KEY_SET_VALUE. (https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regopenkeyexa, ms.date 2018-12-05, updated 2025-07-01)
- Access rights, with values as printed on the page: KEY_ALL_ACCESS 0xF003F; KEY_CREATE_LINK 0x0020 (reserved for system use); KEY_CREATE_SUB_KEY 0x0004; KEY_ENUMERATE_SUB_KEYS 0x0008; KEY_EXECUTE 0x20019 (equals KEY_READ); KEY_NOTIFY 0x0010; KEY_QUERY_VALUE 0x0001; KEY_READ 0x20019; KEY_SET_VALUE 0x0002; KEY_WOW64_32KEY 0x0200; KEY_WOW64_64KEY 0x0100; KEY_WRITE 0x20006. (https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-key-security-and-access-rights, ms.date 2018-05-31, updated 2025-03-11)
- Registry keys support DELETE, READ_CONTROL, WRITE_DAC, WRITE_OWNER and ACCESS_SYSTEM_SECURITY, but not SYNCHRONIZE. (same URL)
- The page says the WOW64 flags "are ignored by 32-bit Windows" and must be OR-ed with the other flags that query or access values. (same URL)
- Access check: RegOpenKeyEx checks samDesired against the key's security descriptor and fails if denied. (same URL)
- Value types: the page gives names only, as defined in winnt.h: REG_BINARY, REG_DWORD, REG_DWORD_LITTLE_ENDIAN (defined as REG_DWORD), REG_DWORD_BIG_ENDIAN, REG_EXPAND_SZ, REG_LINK (target path of a symbolic link created with REG_OPTION_CREATE_LINK), REG_MULTI_SZ, REG_NONE, REG_QWORD, REG_QWORD_LITTLE_ENDIAN (defined as REG_QWORD), REG_SZ. (https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-value-types, ms.date 2023-02-08, updated 2025-03-11)
- UNVERIFIED: the numeric values of the types (REG_NONE through REG_QWORD). The page does not print them. Pull them from the current winnt.h in the Windows SDK, not from memory.
- The value-types page says REG_MULTI_SZ ends with an empty string, so the data ends in two NULs, and an empty multi-string is a single `\0`. Its byte count must include the final terminator. (same URL)
- The value-types page says a REG_SZ byte count must include the terminating NUL (strlen + 1). (same URL)
- RegNotifyChangeKeyValue: `LSTATUS RegNotifyChangeKeyValue(HKEY hKey, BOOL bWatchSubtree, DWORD dwNotifyFilter, HANDLE hEvent, BOOL fAsynchronous)`. The key must be open with KEY_NOTIFY. Filters: REG_NOTIFY_CHANGE_NAME 0x1, REG_NOTIFY_CHANGE_ATTRIBUTES 0x2, REG_NOTIFY_CHANGE_LAST_SET 0x4, REG_NOTIFY_CHANGE_SECURITY 0x8, REG_NOTIFY_THREAD_AGNOSTIC 0x10000000 (Windows 8+). It needs a local handle; a remote handle returns ERROR_INVALID_HANDLE. It detects one change per call. It does not detect changes made by RegRestoreKey. Closing the key signals the event. Do not call it twice with the same key and different parameters. It must run on a persistent thread unless REG_NOTIFY_THREAD_AGNOSTIC is set. (https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regnotifychangekeyvalue, ms.date 2018-12-05, updated 2026-05-15)
- UNVERIFIED (signature not read): RegCreateKeyEx, RegQueryValueEx, RegGetValue, RegSetValueEx, RegEnumKeyEx, RegEnumValue, RegDeleteKeyEx, RegDeleteValue, RegQueryInfoKey, RegCloseKey. Only their names and one-line descriptions were read (index page). Read each function page before implementing.

## Q2. Predefined keys

- The predefined-keys page lists these handles: HKEY_CLASSES_ROOT, HKEY_CURRENT_CONFIG, HKEY_CURRENT_USER, HKEY_CURRENT_USER_LOCAL_SETTINGS, HKEY_LOCAL_MACHINE, HKEY_PERFORMANCE_DATA, HKEY_PERFORMANCE_NLSTEXT, HKEY_PERFORMANCE_TEXT, HKEY_USERS. (https://learn.microsoft.com/en-us/windows/win32/sysinfo/predefined-keys, ms.date 2018-05-31, updated 2025-03-11)
- HKEY_CURRENT_CONFIG: "is an alias for HKEY_LOCAL_MACHINE\System\CurrentControlSet\Hardware Profiles\Current". (same URL)
- HKEY_PERFORMANCE_DATA: "The data is not actually stored in the registry; the registry functions cause the system to collect the data from its source." (same URL)
- HKEY_PERFORMANCE_NLSTEXT and HKEY_PERFORMANCE_TEXT are not available to Regedit or Regedt32. (same URL)
- HKEY_USERS: "define the default user configuration for new users on the local computer and the user configuration for the current user." (same URL)
- HKEY_CURRENT_USER: mapping to HKEY_USERS is per process, set the first time the process uses HKCU. It is based on the first thread's security context and falls back to HKEY_USERS\.Default. It then persists. Services that impersonate should use RegOpenCurrentUser. (same URL)
- HKEY_CURRENT_USER_LOCAL_SETTINGS is excluded from roaming profiles. Supported from Windows 7. (same URL)
- The predefined handles are not thread-safe: closing one in a thread affects the others. (same URL)
- Shared-keys page: "HKEY_CURRENT_USER is a symbolic link to HKEY_USERS\[SID]". "HKEY_USERS\[SID]\SOFTWARE\Classes is a symbolic link to HKEY_USERS\[SID]_Classes". (https://learn.microsoft.com/en-us/windows/win32/winprog64/shared-registry-keys, ms.date 2021-01-23, updated 2025-10-23)
- HKEY_CLASSES_ROOT: a merged view of HKLM\Software\Classes (defaults) and HKCU\Software\Classes (per-user, which wins on conflict). (https://learn.microsoft.com/en-us/windows/win32/sysinfo/hkey-classes-root-key, ms.date 2018-05-31, updated 2025-03-11)
- HKCR writes: a new subkey goes to HKLM\Software\Classes. A value write goes to HKCU\Software\Classes if that key already exists there, otherwise to HKLM. Processes not running as the interactive user should open HKLM\Software\Classes directly or use RegOpenUserClassesRoot. (same URL)
- The merged-view detail page (merged-view-of-hkey-classes-root) was linked from the HKCR page but NOT read. (same URL)
- UNVERIFIED: that HKEY_LOCAL_MACHINE is `\Registry\Machine` and HKEY_USERS is `\Registry\User`. No Microsoft page I opened says this. The ZwCreateKey page says only that "The pathnames of registry keys begin with \Registry". (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwcreatekey, ms.date 2022-12-14)
- UNVERIFIED: HKEY_CURRENT_USER path under HKEY_USERS as a SID string, other than the symbolic-link text above.

## Q3. Element size limits

- Key name: 255 characters. The page says the limit "includes the absolute path of the key in the registry, always starting at a base key, for example, HKEY_LOCAL_MACHINE." (https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-element-size-limits, ms.date 2022-07-22, updated 2025-03-11)
- Value name: 16,383 characters. Windows 2000 had 260 ANSI characters, or 16,383 Unicode. (same URL)
- Value data: "Available memory (latest format)" and "1 MB (standard format)". (same URL)
- Tree depth: 512 levels. Up to 32 levels can be created per single API call. (same URL)
- Values over 2,048 bytes should be stored in a file, per the page's advice, and the file path kept in the registry. (same URL)
- The page defers format detail to the "Registry files" page. (same URL)
- The RegOpenKeyEx page points to this page for key-name limits. (https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regopenkeyexa)
- Other limits (for example, subkey count per key or total registry size): not on this page. GetSystemRegistryQuota is listed on the index page but its limits were NOT read. UNVERIFIED.

## Q4. WOW64 redirection and reflection

- Default: a 32-bit app on WOW64 sees the 32-bit view, a 64-bit app sees the 64-bit view. (https://learn.microsoft.com/en-us/windows/win32/winprog64/accessing-an-alternate-registry-view, ms.date 2018-05-31, updated 2025-03-13)
- KEY_WOW64_64KEY (0x0100): access a 64-bit key from either a 32-bit or 64-bit app. (same URL)
- KEY_WOW64_32KEY (0x0200): access a 32-bit key from either. The page says: "Windows 10 on ARM: This refers to the 32-bit ARM registry view for 32-bit ARM processes and the 32-bit x86 registry view for 32-bit x86 and 64-bit ARM64 processes." (same URL)
- The flags apply to RegCreateKeyEx, RegDeleteKeyEx and RegOpenKeyEx. Setting both fails with ERROR_INVALID_PARAMETER. RegDeleteKey cannot reach an alternate view. (same URL)
- Child operations must reuse the same flag. Enumerate both views in two passes. (same URL)
- Wow6432Node and WowAA32Node are reserved. (same URL)
- Redirector: the physical location of redirected keys "should be considered reserved by the system." Example: HKLM\Software maps to HKLM\Software\Wow6432Node. Windows 10 on ARM adds a separate 32-bit ARM view, with physical location WowAA32Node. (https://learn.microsoft.com/en-us/windows/win32/winprog64/registry-redirector, ms.date 2018-05-31, updated 2025-04-15)
- Redirector rewrite rule: for 32-bit apps, REG_SZ/REG_EXPAND_SZ data starting with %ProgramFiles% or %commonprogramfiles% is rewritten to %ProgramFiles(x86)% or %commonprogramfiles(x86)%. The match is case-sensitive, the string must be under MAX_PATH*2+15 characters, and it does not apply when the key is opened with KEY_WOW64_64KEY. Strings containing system32 are rewritten to syswow64. (same URL)
- Shared vs redirected (table): HKLM is Shared. HKLM\SOFTWARE is Redirected. Under HKLM\SOFTWARE: Microsoft\Windows NT\CurrentVersion\Fonts is Shared. Microsoft\Windows NT\CurrentVersion\Image File Execution Options is Redirected (pre-Win7 column; current column says Shared). Keys with no parent in the table are Shared. (https://learn.microsoft.com/en-us/windows/win32/winprog64/shared-registry-keys, ms.date 2021-01-23, updated 2025-10-23)
- Shared-keys table, Windows 7 and later: HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths is Shared. HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies is Shared. HKLM\SOFTWARE\Classes is Shared. HKLM\SOFTWARE\Classes\CLSID is Redirected. HKCU\SOFTWARE\Classes\CLSID is Redirected. HKCU\SOFTWARE is Shared. (same URL)
- Caveat: that table is version-dependent. The "Shared" entries under Win7+ and the Windows XP/Vista columns differ. Read the table yourself before implementing the exact list. (same URL)
- Reflection: the reflection feature applies only to Windows Server 2008, Vista, Server 2003 and XP. "Starting with Windows 7 and Windows Server 2008 R2, WOW64 no longer uses registry reflection." (https://learn.microsoft.com/en-us/windows/win32/winprog64/registry-reflection, ms.date 2018-05-31, updated 2025-03-13)
- The reflection page says "Reflected keys should not be used in transacted registry operations." (same URL)
- ARM64 native vs x64: the Arm emulation page (ms.date 2025-11-06) says: "For x86 apps, the WOW64 layer of Windows allows x86 code to run on the Arm64 version of Windows ... This means that x86 apps on Arm are protected with filesystem and registry redirection." And: "For x64 apps, there's no WOW64 layer and no separate registry or folder of Windows system binaries." "x64 applications can access the entire OS, both filesystem and registry, without the need for special code." (https://learn.microsoft.com/en-us/windows/arm/apps-on-arm-x86-emulation)
- Emulation page: "Windows 11 on Arm supports emulation of both x86 and x64 apps ... Windows 10 on Arm also supports emulation, but only for x86 apps."
- Emulation page: "An x86 or x64 app doesn't know that it's running on a Windows on Arm PC, unless it calls specific APIs ... such as IsWoW64Process2."
- Answer to the question "does ARM64 share the native view with x64?": the emulation page implies the x64 and Arm64 native processes see one registry (no WOW64 layer for x64 on Arm), but it does not say "ARM64 processes share the x64 native view" in those words. Treat that as INFERRED. The KEY_WOW64 page's line that x86 and ARM64 processes both use the 32-bit x86 view is the only direct statement. Best reading: an ARM64 process uses the native (non-redirected) view; an x86 process (run under emulation) uses the Wow6432Node view.
- UNVERIFIED: a dedicated "Windows on ARM registry" page that spells out ARM64 keys. None was found.
- Gotcha: the redirected list and its rules are documented as version-dependent by Microsoft. Re-check on target builds.

## Q5. NT-level (WDK) routines

- ZwCreateKey: `NTSTATUS ZwCreateKey(PHANDLE KeyHandle, ACCESS_MASK DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, ULONG TitleIndex, PUNICODE_STRING Class, ULONG CreateOptions, PULONG Disposition)`. IRQL PASSIVE_LEVEL. Options: REG_OPTION_VOLATILE, REG_OPTION_NON_VOLATILE, REG_OPTION_CREATE_LINK and REG_OPTION_BACKUP_RESTORE (last two not for device/intermediate drivers). Disposition: REG_CREATED_NEW_KEY or REG_OPENED_EXISTING_KEY. Path must begin with \Registry, or be relative to RootDirectory. Existing keys are opened and not changed. Use OBJ_KERNEL_HANDLE outside system thread context. From user mode, call NtCreateKey. (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwcreatekey, ms.date 2022-12-14, updated 2024-02-22)
- ZwQueryValueKey: `NTSTATUS ZwQueryValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName, KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass, PVOID KeyValueInformation, ULONG Length, PULONG ResultLength)`. Errors: STATUS_OBJECT_NAME_NOT_FOUND; STATUS_BUFFER_OVERFLOW (partial data written); STATUS_BUFFER_TOO_SMALL (no data written); STATUS_INVALID_PARAMETER. Handle needs KEY_QUERY_VALUE. ResultLength gives the required size on overflow. PASSIVE_LEVEL. (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwqueryvaluekey, ms.date 2022-12-15, updated 2024-02-22)
- ZwEnumerateValueKey: `NTSTATUS ZwEnumerateValueKey(HANDLE KeyHandle, ULONG Index, KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass, PVOID KeyValueInformation, ULONG Length, PULONG ResultLength)`. STATUS_NO_MORE_ENTRIES when Index is out of range. "Two calls to ZwEnumerateValueKey with the same Index are not guaranteed to return the same results." Handle needs KEY_QUERY_VALUE. (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwenumeratevaluekey, ms.date 2022-12-14, updated 2024-02-22)
- The ZwEnumerateValueKey page's parameter text describes Index as "the zero-based index of the subkey" (a doc copy error; it is a value index). (same URL)
- KEY_VALUE_INFORMATION_CLASS: KeyValueBasicInformation, KeyValueFullInformation, KeyValuePartialInformation, KeyValueFullInformationAlign64, KeyValuePartialInformationAlign64, KeyValueLayerInformation, MaxKeyValueInfoClass. The two Align64 classes return STATUS_DATATYPE_MISALIGNMENT if the buffer is not 8-byte aligned. (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ne-wdm-_key_value_information_class, ms.date 2018-04-30, updated 2024-02-22)
- The KEY_VALUE_*_INFORMATION struct layouts (KEY_VALUE_BASIC_INFORMATION, KEY_VALUE_FULL_INFORMATION, KEY_VALUE_PARTIAL_INFORMATION) were linked from the enum page but NOT read. UNVERIFIED fields.
- The WDM index page was read only to the first 100k characters. It showed CmCallbackGetKeyObjectID, IoOpenDeviceRegistryKey, IoOpenDriverRegistryKey, and no Zw* routines. ZwOpenKey, ZwOpenKeyEx, ZwSetValueKey, ZwEnumerateKey, ZwDeleteKey and ZwDeleteValueKey were NOT read. UNVERIFIED.
- Kernel rule: the ZwCreateKey page lists DDI rules ZwRegistryCreate and ZwRegistryOpen, which affect drivers only. (https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwcreatekey)

## Q6. Hive file format (regf), .reg text format, and transaction logs

- Microsoft documents the hive file format? Not on any page I opened. The Microsoft "Registry files" page covers only RegSaveKey/RegSaveKeyEx/RegLoadKey/RegReplaceKey/RegRestoreKey behaviour and the two file formats. (https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-files, ms.date 2018-05-31, updated 2025-04-15)
- Registry files page: "Registry files have the following two formats: standard and latest. The standard format is the only format supported by Windows 2000." The latest format "is supported starting with Windows XP. Registry files that are created in this format cannot be loaded on Windows 2000." RegSaveKey writes the standard format. RegSaveKeyEx with REG_LATEST_FORMAT writes the latest. (same URL)
- Registry files page: RegSaveKey and RegSaveKeyEx create the file with the archive attribute, in the process's current directory for local keys and in %systemroot%\system32 for remote keys. (same URL)
- Registry files page: RegReplaceKey takes effect at the next boot. RegRestoreKey replaces the subkeys and values below the key. (same URL)
- The Microsoft file format docs do not describe the transaction log (.LOG) format. UNVERIFIED for anything Microsoft-authored about it.

Community spec: Maxim Suhanov, "Windows registry file format specification" (GitHub repo msuhanov/regf). Read via the blob page as a summary, so verify exact wording against the file before quoting it.
- Licence (per the blob page, quoted as: "This work is licensed under the Creative Commons Attribution 4.0 International License." Copyright "© 2015-2018 Maxim Suhanov"). That is CC BY 4.0. Community licence: this is the author's own statement, not a Microsoft one. Note that the fetch returned a summary, not verbatim text. UNVERIFIED verbatim.
- Base block: a 4096-byte header at the start of a primary hive file. Contains the "regf" signature, primary and secondary sequence numbers (detect incomplete writes), a last-written timestamp, version numbers, the root cell offset, the hive bins data size, and a debugging file name. An XOR-32 checksum covers the first 508 bytes. Windows 10 uses reserved space for transaction GUIDs, flags, and a last-reorganization timestamp. (https://github.com/msuhanov/regf/blob/master/Windows%20registry%20file%20format%20specification.md, copyright 2015-2018; page date not shown; community)
- Hive bins (hbin): 32-byte header with "hbin" signature, offset and size (multiple of 4096). The first bin's timestamp backs up the base block's last-written time. Cells fill each bin with no gaps. (same URL)
- Cells: a size field. Negative means allocated, positive means free. Types: nk (key node: flags, timestamps, parent offset, subkey and value list offsets, security offset, class name offset, key name); vk (value: name, data size, type, flags, and data offset or inline data; high bit of size marks inline); sk (security descriptor, doubly linked, with a reference count); lf (fast leaf, 4-character name hint); lh (hash leaf, name hash, used when minor version > 4); li (index leaf, key node offsets only); ri (index root, offsets to subkey lists); db (big data, used for data over 16344 bytes, pointing to segments of up to 16344 bytes). (same URL)
- Transaction logs, old format: a partial base block copy, a "DIRT" dirty-page bitmap (one bit per 512-byte page), then the dirty pages. Dual logging uses LOG1 and LOG2. (same URL)
- Transaction logs, new format (Windows 8.1 and Server 2012 R2 onward): a base block copy with file type 6, then "HvLE" entries with size, sequence number, hive bins size, page references and two Marvin32 hashes. Recovery applies entries in order and stops at the first invalid one. (same URL)
- The summary calls the spec's version coverage Windows 10 and 8.1 specific. Versions and exact field offsets: read the spec before implementing. UNVERIFIED offsets from this summary.
- Real-world implementation #1 (community): hivex, libguestfs. "This is a self-contained library for reading and writing Windows Registry 'hive' binary files." Licence: "The license for this library is LGPL v2.1, but not later versions." Copyright (C) 2009-2022 Red Hat Inc. It reads only NT-format hives, not Windows 3.1 or 95/98/ME. Write needs a write open flag and a commit call. (https://github.com/libguestfs/hivex, copyright dated in README; repo date not shown; community)
- Licence note for C2O: hivex is LGPL v2.1 (not "or later"). Any reuse of its code carries LGPL obligations. Clean-room means implementing from the spec, not copying. Get a licence opinion if that matters.
- Real-world implementation #2: msuhanov/regf repo, which holds the spec and no parser code in the page I read (the repo page showed only the spec and an images folder). Its repo licence was NOT shown. UNVERIFIED licence for the repo beyond the spec's CC BY 4.0 note.
- .reg text format: the search summary (not a page I read) says the Microsoft article is KB 310516 and describes: export with regedit, then edit. Delete a key by putting a hyphen inside the brackets, for example `[-HKEY_LOCAL_MACHINE\...]`. Delete a value by putting a hyphen after the equals sign. The file needs a blank line at the bottom. The fetched KB 310516 page was the support landing page, not the article. UNVERIFIED: header line text ("Windows Registry Editor Version 5.00") and the hex type syntax (hex:, hex(2):, dword:). Pull these from the article itself before implementing.
- Source for .reg: https://support.microsoft.com/kb/310516 (fetched, but the landing page was returned, not the article; UNVERIFIED).

## Q7. Keys and values that programs read at startup

Confirmed from Microsoft pages:
- HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\<product GUID>: Windows Installer writes these values. DisplayName (from ProductName), DisplayVersion, Publisher (from Manufacturer), VersionMajor, VersionMinor, Version, HelpLink, HelpTelephone, InstallDate, InstallLocation (ARPINSTALLLOCATION), InstallSource (SourceDir), URLInfoAbout, URLUpdateInfo, Comments, Contact, EstimatedSize, Language, ModifyPath, Readme, UninstallString (set by Windows Installer), SettingsIdentifier. The subkey is named by the product code GUID. (https://learn.microsoft.com/en-us/windows/win32/msi/uninstall-registry-key, ms.date 2018-05-31, updated 2025-04-15)
- Inferred, not confirmed: 32-bit installers write Uninstall under Wow6432Node. Basis: the redirector page says HKLM\SOFTWARE is redirected (see Q4). UNVERIFIED for this key path specifically.
- App Paths: HKLM or HKCU\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\<file.exe>. (Default) is the full path (REG_SZ). Path is a semicolon-separated list prepended to PATH (REG_SZ, or REG_EXPAND_SZ, commonly %ProgramFiles%). DropTarget (CLSID), UseUrl (REG_DWORD 1), DontUseDesktopChangeRouter (REG_DWORD 1), SupportedProtocols are also documented. The per-user App Paths is preferred for per-user installs. (https://learn.microsoft.com/en-us/windows/win32/shell/app-registration, ms.date 2018-05-31, updated 2025-07-03)
- The App Paths entry is read by ShellExecuteEx. The search order also lists PATH and System32. (same URL)
- App Paths is Shared under WOW64 from Win7 on (shared-keys table). (https://learn.microsoft.com/en-us/windows/win32/winprog64/shared-registry-keys)
- HKCR\Applications\<name.exe> (shell\verb, DefaultIcon, FriendlyAppName, SupportedTypes, NoOpenWith, IsHostApp, NoStartPage, etc.) and HKCR\SystemFileAssociations for perceived types and verbs are documented on the app-registration page. (same URL)
- File associations: HKCR\.ext (default = ProgID) and ProgID keys with shell\<verb>\command. Documented on the app-registration page (verb and ProgID example) and the HKCR page. Exact command syntax not verified beyond the examples.
- HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts is Shared under WOW64. (shared-keys page)

Community (winreg-kb, undated page; licence not shown on the page):
- HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion: ProductName (REG_SZ, example "Microsoft Windows XP"), CurrentVersion (REG_SZ, "Major and minor version", example 5.1), CurrentBuild (REG_SZ, marked "Obsolete"), CurrentBuildNumber (REG_SZ, "Current build number"), PathName (REG_SZ, "Windows path name", example C:\Windows), SystemRoot, InstallDate (REG_LONG), RegisteredOwner, RegisteredOrganization, ProductId, SoftwareType, CSDVersion. The page's examples are from XP-era builds. (https://winreg-kb.readthedocs.io/en/latest/sources/system-keys/Windows-product-information.html, undated)
- The same page is an XP-era reference (examples like 2600 and 1.511.1). Current values on Windows 11 must be read on a live system. UNVERIFIED against current Windows.
- HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion: ProgramFilesDir (maps to %ProgramFiles%), ProgramFilesDir (x86) (maps to %ProgramFiles(x86)%), CommonFilesDir (maps to %CommonProgramFiles%), CommonFilesDir (x86) (maps to %CommonProgramFiles(x86)%). The page spells the env names "%CommomProgramFiles%" (a typo in the source). (https://winreg-kb.readthedocs.io/en/latest/sources/system-keys/Windows-system-locations.html, undated; community)
- ProgramW6432Dir: not on that page. UNVERIFIED.
- The winreg-kb pages give no licence. Do not reuse text from them without checking.

Not researched (no source opened):
- HKCU\Control Panel\International: UNVERIFIED.
- HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment: UNVERIFIED.
- Shell folder keys (User Shell Folders): UNVERIFIED.
- Startup-time keys read by the CRT or common runtimes (.NET, VC++ redistributables): UNVERIFIED.

## Q8. Breaking changes and gotchas

- Registry reflection ended at Windows 7 (reflection page). Do not design for reflection.
- Redirected key list changed between XP/Vista and Win7+ (shared-keys table, two columns). Verify against the target build.
- ARM64: 32-bit x86 processes under emulation get the Wow6432Node view; x64 processes on ARM64 get no WOW64 layer (emulation page). The Win10-on-ARM WowAA32Node view exists for 32-bit ARM processes only.
- Wow6432Node and WowAA32Node are reserved; never hard-code physical paths (redirector page).
- Predefined handles are not thread-safe (predefined-keys page). Services that impersonate must use RegOpenCurrentUser and RegDisablePredefinedCacheEx (predefined-keys page).
- Value strings: REG_SZ/REG_EXPAND_SZ/REG_MULTI_SZ may be stored without the terminator; always null-terminate on read (value-types page).
- RegNotifyChangeKeyValue is one-shot and leaks a wait if called repeatedly with the same parameters (RegNotifyChangeKeyValue page).
- RegSaveKey writes the standard format only; RegSaveKeyEx with REG_LATEST_FORMAT is needed for the newer layout, which cannot load on Windows 2000 (registry-files page).
- ZwEnumerateValueKey's Index parameter is a value index; the doc text calls it a subkey index (copy error). Also, same index is not guaranteed to return the same result.

## Unverified (summary)

- Numeric values of REG_* types (not printed on the value-types page).
- HKLM = \Registry\Machine, HKU = \Registry\User.
- Signatures of RegCreateKeyEx, RegQueryValueEx, RegGetValue, RegSetValueEx, RegEnumKeyEx, RegEnumValue, RegDeleteKeyEx, RegDeleteValue, RegQueryInfoKey, RegCloseKey (only names read).
- Signatures and behaviour of ZwOpenKey(Ex), ZwSetValueKey, ZwEnumerateKey, ZwDeleteKey, ZwDeleteValueKey (not read).
- KEY_VALUE_BASIC/FULL/PARTIAL_INFORMATION struct layouts.
- .reg header line and hex-type syntax (KB 310516 article not read).
- Suhanov spec licence wording (read as a summary of the GitHub blob page; verify verbatim).
- Hive transaction log offsets and the HvLE/DIRT formats (summary only).
- Uninstall key under Wow6432Node for 32-bit installers (inferred).
- Current (Windows 11) values of ProductName, CurrentBuildNumber; ProgramW6432Dir.
- Control Panel\International, Session Manager Environment, shell folder keys.
- GetSystemRegistryQuota limits and subkey/value count limits.

## Sources

| Title | URL | Page date (ms.date / updated) | What it gave |
|---|---|---|---|
| Registry Functions (Win32) | https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-functions | 2025-07-18 / 2026-07-17 | Function index (Q1), shell wrappers, advice on rights, null termination |
| RegOpenKeyExA | https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regopenkeyexa | 2018-12-05 / 2025-07-01 | Signature, samDesired, REG_OPTION_OPEN_LINK, NULL subkey behaviour |
| RegNotifyChangeKeyValue | https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regnotifychangekeyvalue | 2018-12-05 / 2026-05-15 | Signature, filters, remote handle error, one-shot behaviour |
| Registry Key Security and Access Rights | https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-key-security-and-access-rights | 2018-05-31 / 2025-03-11 | Access rights with values, KEY_WOW64 flags |
| Registry Value Types | https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-value-types | 2023-02-08 / 2025-03-11 | Type names (no numbers), null-terminator rules |
| Predefined Keys | https://learn.microsoft.com/en-us/windows/win32/sysinfo/predefined-keys | 2018-05-31 / 2025-03-11 | Predefined handles and descriptions (Q2) |
| HKEY_CLASSES_ROOT Key | https://learn.microsoft.com/en-us/windows/win32/sysinfo/hkey-classes-root-key | 2018-05-31 / 2025-03-11 | HKCR merge and write rules |
| Registry Element Size Limits | https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-element-size-limits | 2022-07-22 / 2025-03-11 | Key 255, value name 16,383, value 1 MB standard / memory latest, 512 levels (Q3) |
| Accessing an Alternate Registry View | https://learn.microsoft.com/en-us/windows/win32/winprog64/accessing-an-alternate-registry-view | 2018-05-31 / 2025-03-13 | KEY_WOW64 flags, ARM64 note (Q4) |
| Registry Keys Affected by WOW64 | https://learn.microsoft.com/en-us/windows/win32/winprog64/shared-registry-keys | 2021-01-23 / 2025-10-23 | Redirected/shared table, HKCU symlink, Wow6432Node symlinks (Q4) |
| Registry Redirector | https://learn.microsoft.com/en-us/windows/win32/winprog64/registry-redirector | 2018-05-31 / 2025-04-15 | Redirection mapping, WowAA32Node, %ProgramFiles% rewrite (Q4) |
| Registry Reflection | https://learn.microsoft.com/en-us/windows/win32/winprog64/registry-reflection | 2018-05-31 / 2025-03-13 | Reflection removed at Win7 (Q4) |
| How emulation works on Arm | https://learn.microsoft.com/en-us/windows/arm/apps-on-arm-x86-emulation | 2025-11-06 / 2025-11-07 | x86 under WOW64 with redirection, x64 with no WOW64 layer (Q4) |
| ZwCreateKey | https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwcreatekey | 2022-12-14 / 2024-02-22 | NT signature, options, \Registry path (Q5) |
| ZwQueryValueKey | https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwqueryvaluekey | 2022-12-15 / 2024-02-22 | NT signature, return codes (Q5) |
| ZwEnumerateValueKey | https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-zwenumeratevaluekey | 2022-12-14 / 2024-02-22 | Signature, STATUS_NO_MORE_ENTRIES (Q5) |
| _KEY_VALUE_INFORMATION_CLASS | https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ne-wdm-_key_value_information_class | 2018-04-30 / 2024-02-22 | Enum members (Q5) |
| WDM routines index | https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ | 2023-01-05 (as shown) | Partial read only; no Zw* registry routines in first 100k chars |
| Registry files | https://learn.microsoft.com/en-us/windows/win32/sysinfo/registry-files | 2018-05-31 / 2025-04-15 | Standard vs latest format, RegSaveKey/RegLoadKey behaviour (Q6) |
| Windows Installer: Uninstall registry key | https://learn.microsoft.com/en-us/windows/win32/msi/uninstall-registry-key | 2018-05-31 / 2025-04-15 | Uninstall value names (Q7) |
| Application Registration | https://learn.microsoft.com/en-us/windows/win32/shell/app-registration | 2018-05-31 / 2025-07-03 | App Paths, Applications, SystemFileAssociations (Q7) |
| Suhanov, Windows registry file format specification (community, CC BY 4.0 per summary) | https://github.com/msuhanov/regf/blob/master/Windows%20registry%20file%20format%20specification.md | copyright 2015-2018; no page date | Base block, hbin, cell types, transaction logs (Q6) |
| msuhanov/regf repo page (community) | https://github.com/msuhanov/regf | not shown | Repo contents only; no licence shown |
| hivex (libguestfs, community, LGPL v2.1 not later) | https://github.com/libguestfs/hivex | copyright 2009-2022 (README) | Real-world regf reader/writer; licence (Q6) |
| Microsoft Support KB 310516 (.reg files) | https://support.microsoft.com/kb/310516 | not read (landing page returned) | UNVERIFIED; syntax from search summary only |
| winreg-kb: Windows product information (community) | https://winreg-kb.readthedocs.io/en/latest/sources/system-keys/Windows-product-information.html | undated; no licence shown | ProductName, CurrentVersion, CurrentBuild values (Q7) |
| winreg-kb: Windows system locations (community) | https://winreg-kb.readthedocs.io/en/latest/sources/system-keys/Windows-system-locations.html | undated; no licence shown | ProgramFilesDir, CommonFilesDir and (x86) variants (Q7) |
