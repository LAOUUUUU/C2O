# C2O clean-room research: Microsoft specs, licences, headers, fonts, trademarks

Read 2026-12-01 by a Haiku research agent; not legal advice.

Scope: public primary sources only. Wine and ReactOS source code was not read. Quotes come from the pages in the sources table. Anything marked UNVERIFIED was not confirmed from a page I opened.

## 1. Open Specifications Promise (OSP) and Microsoft Community Promise

What they cover
- OSP (Published Sept 12, 2006; revised Feb 24, 2023): Microsoft "irrevocably promises not to assert any Microsoft Necessary Claims" for implementations that conform to a Covered Specification. It is a patent promise. The FAQ says copyright is not part of it: "Copyrights in the Covered Specifications are not provided through the OSP."
- The OSP covers the required parts and the required elements of optional portions. It does not cover things "merely referenced" in a spec.
- Suspension: the promise lapses for a party that "files, maintains or voluntarily participates in a patent infringement lawsuit against a Microsoft implementation" of the same spec.
- Community Promise (Published Sept 12, 2007; revised Jan 31, 2023): same structure. Covers "the identified version" of each listed spec; "New versions ... will be separately considered for addition to the list and are covered only if specifically listed."
- The OSP applies to any implementer, including open source and GPL distributions, per the FAQ.

Coverage check against the two lists I read

| Spec | On OSP list | On Community Promise list | Notes |
|---|---|---|---|
| [MS-CFB] | Yes, under "Windows Compound Formats" | No | Spec page: rev 13.0, 10/26/2026 |
| [MS-CAB] | No | No | No Open Specifications page located (UNVERIFIED that one exists) |
| [MS-MCI] | No | No | No page located (UNVERIFIED) |
| [MS-PATCH] | No | No | Spec page not opened (see Unverified) |
| [MS-OLEPS] | No | No | Spec page opened; IP notice not in the extract |
| [MS-ERREF] | No | No | Rev 23.0, 11/19/2024; IP notice read |
| [MS-DTYP] | No | No | Rev 42.0, 11/19/2024; IP notice read |
| PE/COFF | No | No | See section 2 |

Per-spec IP notice (identical on the MS-CFB, MS-DTYP and MS-ERREF pages)
- Copies may be made "to develop implementations of the technologies that are described"; portions may be distributed "in your implementations ... or in your documentation as necessary to properly document the implementation."
- Schemas, IDLs and code samples may be distributed "with or without modification."
- "Regardless of any other terms that are contained in the terms of use for the Microsoft website that hosts this documentation," those copy rights apply.
- Microsoft "does not claim any trade secret rights." Patents are not licensed by the notice itself. "A given Open Specifications document might be covered by" the OSP or Community Promise.
- Practical reading: quoting spec tables in C2O's own docs is allowed for implementation and documentation. The OSP/CP list decides only patent cover.

## 2. PE/COFF specification

- Current Learn page (https://learn.microsoft.com/en-us/windows/win32/debug/pe-format; metadata updated 2026-09-10): it carries the note "This document is provided to aid in the development of tools and applications for Windows but is not guaranteed to be a complete specification in all respects. Microsoft reserves the right to alter this document without notice," and "This revision ... replaces all previous revisions." I saw no copyright or licence paragraph in the parts I read. The band of roughly 100k to 170k characters (of about 184k) was not fully read.
- Last explicit licence I could read: the Revision 11 PDF (Jan 23, 2017), via a third-party copy at https://coffi.readthedocs.io/en/latest/pecoff_v11.pdf. Its Legal Notice says:
  - Microsoft "will grant a royalty-free license ... to any Microsoft patent claims (if any exist)" "for the limited purpose of implementing and complying with the required portions of this specification only in the software development tools known as compilers, linkers, and assemblers targeting Microsoft Windows."
  - "no part of this specification may be reproduced, stored in or introduced into a retrieval system, modified or used in a derivative work ... without the express written permission of Microsoft."
  - "the furnishing of this specification does not give you any license to any intellectual property rights."
  - Provided "AS IS." Trademarks may not be used in advertising "without specific, written prior permission."
- Learn Terms of Use (https://learn.microsoft.com/en-us/legal/termsofuse; ms.date 2025-05-12): documents may be used "for informational and non-commercial or personal use only" with "no modifications"; "Certain documentation may be subject to explicit license terms separate from the terms contained here ... the explicit license terms control."
- OSP: PE/COFF is not on the OSP or Community Promise list, so no promise of patent cover is shown for it.
- Gap: I could not confirm whether the 2017 Rev 11 notice still governs the current Learn page, or whether only the Learn ToU applies (UNVERIFIED).
- History only: a 2006 archived blog (https://learn.microsoft.com/en-us/archive/blogs/ronpih/new-version-of-the-microsoft-pecoff-spec, 2006-10-28) says the spec moved to the WHDC site. It gives no licence.

## 3. Windows SDK / WDK headers, mingw-w64 headers, win32metadata

Windows SDK headers
- The current SDK licence was not read. Search results point to an sdk_license.rtf inside the SDK install as the authoritative text (UNVERIFIED for headers and for ucrtbase.dll).

WDK and WSK licences (Microsoft Learn legal pages)
- Enterprise WDK for VS 2015 (https://learn.microsoft.com/legal/windows/hardware/enterprise-wdk-license-2015; ms.date 2019-11-22, updated 2025-11-11): use is "to design, develop and test your device drivers and supporting components." Distributable Code is "the object code form of code listed in REDIST.TXT files plus any of the files listed on the REDIST list." Scope: you "may not ... reverse engineer, decompile or disassemble the software, except and only to the extent that applicable law expressly permits."
- WSK for Windows Factory OS (https://learn.microsoft.com/en-us/legal/windows/hardware/wsk-license; ms.date 2025-09-30): same reverse-engineering bar. Distributable code is limited to named .efi files and certificates.
- Neither licence lists headers as distributable. Neither says whether reading a public header counts as reverse engineering. That is not answered by these texts.

mingw-w64
- COPYING.MinGW-w64.txt (v2.x branch, https://mingw.googlesource.com/mingw-w64/+/refs/heads/v2.x/COPYING.MinGW-w64/COPYING.MinGW-w64.txt): "DirectX and DDK headers are under GNU LGPLv2.1+ ... and copyrighted by various people. Using these headers doesn't make LGPLv2.1 apply to your code, because these headers files contain only data structure definitions, short macros, and short inline functions."
- The same file lists GCC and binutils (GPLv3+), Red Hat profiling code (GPLv2+), a BSD notice, libmangle and gendef (MIT-style), and PSEH (MIT-style).
- The file's opening licence sentence (ZPL-2.1, public-domain/BSD/LGPL exceptions) and the Wine origin of some headers were only seen in search snippets (UNVERIFIED). Headers are mixed-licence per file: copying one mingw header is a per-file decision.

win32metadata
- README (https://github.com/microsoft/win32metadata; no date visible): "MIT" is named for "All metadata assemblies (e.g. Windows.Win32.winmd)" and for "All tooling in this repository and in the Microsoft.Windows.SDK.Win32Metadata NuGet package."
- The README lists "All Windows headers (e.g. RecompiledIdlHeaders) and Interface Definition Language (IDL) files" under a separate "Windows SDK" heading with no licence named.
- So the winmd is MIT per its README. The README does not say whether the metadata was derived from SDK headers, and whether the MIT grant covers that derivation is UNVERIFIED.

## 4. Google LLC v. Oracle America (2021)

- Holding (syllabus of the slip opinion, No. 18-956, "Decided April 5, 2021"; https://www.supremecourt.gov/opinions/20pdf/18-956_d18f.pdf): "Google's copying of the Java SE API, which included only those lines of code that were needed to allow programmers to put their accrued talents to work in a new and transformative program, was a fair use of that material as a matter of law."
- The syllabus says it "constitutes no part of the opinion of the Court." I read only page 1 of the PDF. I did not read the opinion body, so the Court's reasoning on copyrightability is UNVERIFIED.
- Relevance: it concerned API declaration lines needed to call the API, copied into a new program, and was held fair use. It does not license copying Windows headers or struct layouts.

## 5. ReactOS 2006 audit and Wine policy

ReactOS (https://en.wikipedia.org/wiki/ReactOS, "Internal audit" section; article date not shown)
- Trigger: "A claim was made on 17 January 2006 by developer Hartmut Birr" that ReactOS contained code derived from disassembling Windows.
- Action: "An internal source code audit was conducted to ensure that only clean room reverse engineering was used." Developers signed agreements to follow the reverse-engineering policies.
- Outcome: the audit status came off the ReactOS homepage in September 2007 as the audit neared completion. "Though the audit was completed, specific details were not made public."
- 2017 list post (https://reactos.org/archives/public/ros-dev/2017-June/018444.html, dated 2017-06-24): "Please don't read the leaked source." The leaked kit was described as "designed for trusted companies that have device driver development teams."
- ReactOS's own clean-room policy page returned a bot-protection error and was not read.

Wine
- The Wine Developer FAQ (wiki.winehq.org redirects to gitlab.winehq.org/wine/wine/-/wikis/Developer-FAQ) returned a bot-protection error on both attempts. No current policy text was read.
- Search results listed 2001 to 2010 wine-devel threads (not opened). They describe a wiki rule against using leaked Windows source and against disassembly and tracing of Windows files, with black-box testing accepted. That is UNVERIFIED as current policy.

## 6. Redistribution

Visual C++ runtime
- Learn (https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files; ms.date 2026-04-13): "Distribution of the Visual C++ Runtime Redistributable package, merge modules, and individual binaries is limited to licensed Visual Studio users and is subject to Microsoft Software License Terms." Merge modules are deprecated, and installing into the application folder is not recommended "for servicing reasons."
- VS 2022 redistribution list (https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution; ms.date 2025-11-11): "If you have a validly licensed copy of such software, you may copy and distribute with your program the unmodified form of the files listed below." It names the VC143 CRT merge modules and folders under VC\redist, but not debug_nonredist.
- The list I read does not name ntdll.dll, kernel32.dll or user32.dll.

Universal CRT
- Learn (https://learn.microsoft.com/en-us/cpp/windows/universal-crt-deployment; ms.date 2022-02-07): the UCRT "is a Microsoft Windows operating system component." Local deployment is "supported, but not recommended." The DLLs ship in the Windows SDK at "Windows Kits\10\Redist\ucrt\DLLs." On Windows 10 and 11 "the Universal CRT in the system directory is always used, even if an application includes an application-local copy."

Copying DLLs from a user's own Windows install (legal risk summary)
- The Windows OEM use terms (https://microsoft.com/content/dam/microsoft/usetm/documents/windows/11/oem-(pre-installed)/UseTerms_OEM_Windows_11_English.pdf; "Last updated April 2024") say "The software is licensed, not sold" and grant one instance "on your device." You "may not ... publish, copy (other than the permitted backup copy), rent, lease, or lend the software," "work around any technical restrictions," or "reverse engineer, decompile, or disassemble the software" beyond what law permits.
- Risk: copying system DLLs off one machine for use in C2O or on other machines falls outside these written grants. Retail editions and the Windows retail terms were not read.

## 7. Fonts

- Segoe UI: no free licence was found. Treat it as not redistributable (UNVERIFIED: no Segoe UI licence page was read).
- Selawik (https://github.com/Microsoft/Selawik): "Selawik is an open source replacement for Segoe UI." The page lists "OFL-1.1 license." The reserved font name is not shown. The Releases section is empty. The page does not say it is a fallback or give metric compatibility.
- Liberation (https://github.com/liberationfonts/liberation-fonts): "This Font Software is licensed under the SIL Open Font License, Version 1.1." It aims at metric compatibility with Arial, Times New Roman and Courier New. The page does not name the Sans, Serif and Mono families, and version history is UNVERIFIED.
- Carlito (https://github.com/googlefonts/carlito): "OFL-1.1 license." "metric-compatible with Calibri." Derived from Lato.
- Caladea (https://github.com/googlefonts/caladea): the page references OFL.txt but has no explicit licence line. It says "based on Cambo," with versions 1.000 (09/2012) and 1.001 (02/2013). It does not mention Cambria. A Fedora list snippet suggests an Apache-2.0 licence field for Caladea, which conflicts (UNVERIFIED). Check the font's own licence file.

## 8. Trademarks

- General guidance (https://www.microsoft.com/en-us/legal/intellectualproperty/trademarks; undated):
  - Wordmarks "can be used to truthfully convey information about your product or service," "as long as customers and the public will not be confused into believing Microsoft is affiliated with" the product.
  - Note "if your product, service, or solution is interoperable or compatible with a Microsoft product."
  - "Don't imply an affiliation, endorsement, sponsorship, or approval."
  - "Don't use Microsoft's Brand Assets in the name of your business, product, service, app."
  - Logos and icons "can never be used without an express license."
- Windows guidelines (https://cdn-dynmedia-1.microsoft.com/is/content/microsoftcorp/microsoft/mscle/documents/presentations/Windows_trademark_guidelines_2025.pdf; cover dated "January 2025"): "A trademark use license is required to: Use any Windows logo, symbol or icon. Indicate sponsorship or endorsement by Windows." For other uses, contact a Microsoft representative for approval.
- ".exe" and "Win32 compatible": no rule found in the pages read (UNVERIFIED). "Win32 apps" appears only as a certification-programme name.

## Surprises and gotchas

1. OSP is a patent promise only. Copying spec text is governed by the per-spec IP notice, not the OSP.
2. The Learn ToU forbids copying documents except for personal or non-commercial use. The Open Specifications notice overrides that for spec copies used to implement or document. Keep quotes short and cited.
3. PE/COFF is not under the OSP. The only explicit licence I could read (2017 Rev 11) limits its patent grant to compilers, linkers and assemblers.
4. The WDK and WSK licences both bar reverse engineering and decompiling. Headers are not on their distributable lists.
5. mingw-w64 headers are per-file licensed. The DirectX and DDK headers are LGPL.
6. win32metadata is MIT per its README, but it also references SDK headers and IDL under a separate, unstated licence.
7. Windows OEM terms: "licensed, not sold," one device, no copy except a backup.
8. Selawik is OFL and described as an open replacement for Segoe UI. Metric compatibility is not confirmed.
9. Google v. Oracle is a fair-use holding on its facts. It is not a licence for copying headers.

## Unverified

- Windows SDK licence text (headers, ucrtbase.dll redistribution). Not read; sdk_license.rtf is the authoritative copy.
- Full mingw-w64 COPYING text (ZPL-2.1 line) and the claim that some headers came from Wine. Search snippets only.
- Whether [MS-CAB] and [MS-MCI] have Open Specifications pages. Neither was located, and both are absent from the OSP and Community Promise lists.
- [MS-PATCH]: spec page not opened. A search snippet hedged that it is "possibly covered" by OSP/CP, but neither list I read names it.
- [MS-OLEPS]: IP notice not extracted from the page.
- PE/COFF: the middle band of the current Learn page was not read. Whether the 2017 Rev 11 notice still applies is unknown.
- Wine's current clean-room policy: the Developer FAQ was blocked by bot protection.
- ReactOS clean-room policy page: blocked by bot protection.
- ReactOS Jira CORE-19662 allegation: search snippet only, not a finding.
- Google v. Oracle copyrightability reasoning: the body of the opinion was not read.
- Caladea licence (OFL vs Apache) and Cambria compatibility.
- Liberation family names and version history.
- Selawik reserved font name.
- ".exe" and "Win32 compatible" trademark treatment.
- Segoe UI licence and the retail (non-OEM) Windows terms.
- The Visual Studio "Distributable Code" EULA text itself. The licence directory page (dated 2026-06-15) was opened but does not contain it.

## Sources

| Title | URL | Page date (as shown) | What it gave |
|---|---|---|---|
| [MS-DEVCENTLP] OSP FAQ | https://learn.microsoft.com/en-us/openspecs/dev_center/ms-devcentlp/03347966-f8ff-4d53-a05e-63419d4132e2 | updated 2024-05-31 (metadata) | OSP scope, patent-only, "Copyrights ... not provided through the OSP", suspension, applies to GPL |
| [MS-DEVCENTLP] Open Specification Promise | https://learn.microsoft.com/en-us/openspecs/dev_center/ms-devcentlp/1c24c7c8-28b0-4ce1-a47d-95fe1ff504bc | Published 2006-09-12; revised 2023-02-24 | OSP text and covered list (includes [MS-CFB]; no MS-DTYP, MS-ERREF, MS-OLEPS, MS-CAB, MS-PATCH) |
| [MS-DEVCENTLP] Microsoft Community Promise | https://learn.microsoft.com/en-us/openspecs/dev_center/ms-devcentlp/8b8d1b7a-a10a-4667-9558-6d9c43adf60d | Published 2007-09-12; revised 2023-01-31 | Community Promise text and covered list; new versions need separate listing; no MS-CFB or the other target specs |
| [MS-DEVCENTLP] Interoperability Principles Program | https://learn.microsoft.com/en-us/openspecs/dev_center/ms-devcentlp/d84cac00-b312-44ee-9156-23bde6477c3d | none shown (metadata updated 2024-05-31) | Open-source patent pledge context; Open Protocols/APIs on open access |
| [MS-DTYP] Windows Data Types | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-dtyp | latest 2024-11-19, rev 42.0 | Standard Open Specifications IP notice |
| [MS-CFB] Compound File Binary File Format | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-cfb/ | latest 2026-10-26, rev 13.0 | Standard IP notice; copy and implementation permission |
| [MS-ERREF] Windows Error Codes | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref | latest 2024-11-19, rev 23.0 | Standard IP notice |
| [MS-OLEPS] PropertySetStream topic | https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-oleps/6e65d6fa-6044-4e23-ae71-d65d1e3b1249 | updated 2024-04-23 (metadata) | Spec body only; IP notice not extracted |
| PE Format (Learn) | https://learn.microsoft.com/en-us/windows/win32/debug/pe-format | updated 2026-09-10 (per fetch) | Spec body; "not guaranteed to be a complete specification"; supersedes prior revisions; no licence paragraph seen in read parts |
| PE/COFF Revision 11 (third-party copy) | https://coffi.readthedocs.io/en/latest/pecoff_v11.pdf | Revision 11, 2017-01-23 | Legal Notice: patent grant limited to compilers, linkers, assemblers; no reproduction or derivative works without permission |
| New Version of the Microsoft PE/COFF Spec (archived blog) | https://learn.microsoft.com/en-us/archive/blogs/ronpih/new-version-of-the-microsoft-pecoff-spec | 2006-10-28 | Spec moved to WHDC site (history only) |
| Terms of Use (Learn) | https://learn.microsoft.com/en-us/legal/termsofuse | ms.date 2025-05-12 | Documents: informational, non-commercial use, no modification; explicit licence terms control |
| Google LLC v. Oracle America, slip op. (syllabus) | https://www.supremecourt.gov/opinions/20pdf/18-956_d18f.pdf | Decided 2021-04-05 | Syllabus holding on fair use; syllabus is not part of the opinion |
| microsoft/win32metadata README | https://github.com/microsoft/win32metadata | none shown | MIT for winmd and tooling; SDK headers and IDL listed separately |
| mingw-w64 COPYING.MinGW-w64.txt (v2.x) | https://mingw.googlesource.com/mingw-w64/+/refs/heads/v2.x/COPYING.MinGW-w64/COPYING.MinGW-w64.txt | none shown | DirectX/DDK headers under LGPLv2.1+; other per-component notices |
| Enterprise WDK licence for VS 2015 | https://learn.microsoft.com/legal/windows/hardware/enterprise-wdk-license-2015 | ms.date 2019-11-22; updated 2025-11-11 | Driver development use; REDIST.TXT distribution; no reverse engineering or decompiling |
| Windows System Kit (WSK) licence | https://learn.microsoft.com/en-us/legal/windows/hardware/wsk-license | ms.date 2025-09-30 | Named .efi and certificate distribution only; no reverse engineering |
| Redistribute Visual C++ Files | https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files | ms.date 2026-04-13 | Redistribution limited to licensed VS users; app-local install not recommended |
| Visual Studio 2022 Redistribution | https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution | ms.date 2025-11-11 | REDIST list; VC143 CRT merge modules; debug_nonredist excluded |
| Universal CRT deployment | https://learn.microsoft.com/en-us/cpp/windows/universal-crt-deployment | ms.date 2022-02-07 | UCRT is an OS component; local copies in Windows SDK Redist folder; system UCRT always used on Win10/11 |
| Visual Studio license terms directory | https://visualstudio.microsoft.com/license-terms/ | 2026-06-15 (per page) | Pointer only; Distributable Code text not included |
| Windows OEM use terms (Windows 11, PDF) | https://microsoft.com/content/dam/microsoft/usetm/documents/windows/11/oem-(pre-installed)/UseTerms_OEM_Windows_11_English.pdf | Last updated April 2024 | Licensed not sold; one device; copy and reverse-engineering limits |
| ReactOS (Wikipedia) | https://en.wikipedia.org/wiki/ReactOS | none shown | 2006 claim; internal audit; 2007 status removed; details not published |
| ros-dev mailing list, 2017-06 | https://reactos.org/archives/public/ros-dev/2017-June/018444.html | 2017-06-24 | "Please don't read the leaked source."; leaked kit for trusted driver teams |
| Microsoft trademark guidelines (dos and don'ts) | https://www.microsoft.com/en-us/legal/intellectualproperty/trademarks | none shown | Wordmark use, compatibility notes, no implied endorsement, logos need licence |
| Windows trademark guidelines (PDF) | https://cdn-dynmedia-1.microsoft.com/is/content/microsoftcorp/microsoft/mscle/documents/presentations/Windows_trademark_guidelines_2025.pdf | January 2025 | Trademark licence needed for Windows logo, symbol or icon, and for endorsement claims |
| Selawik (GitHub) | https://github.com/Microsoft/Selawik | none shown | "open source replacement for Segoe UI"; OFL-1.1 |
| Liberation fonts (GitHub) | https://github.com/liberationfonts/liberation-fonts | none shown | SIL OFL 1.1; aims at metric compatibility with Arial, Times New Roman, Courier New |
| Carlito (GitHub) | https://github.com/googlefonts/carlito | none shown | OFL-1.1; metric-compatible with Calibri |
| Caladea (GitHub) | https://github.com/googlefonts/caladea | v1.000 09/2012; v1.001 02/2013 | OFL.txt referenced; based on Cambo; no Cambria mention |
