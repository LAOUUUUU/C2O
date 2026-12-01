# External research: user32 / gdi32 minimum surface, message model, resources, Win32k split (C2O windows track)

Read 2026-12-01 by a Haiku research agent.

Scope: Microsoft Learn pages only (plus one community syscall-table page, marked). No Wine or ReactOS source was read. Every claim below cites a page I opened; anything I could not open or confirm is listed under UNVERIFIED. Page dates are the `ms.date` / `updated_at` shown in the page front matter.

---

## Q1. Minimum user32 surface (hello window + MessageBox)

- Hello-window sample (Module 1) uses `RegisterClass`, `CreateWindowEx`, `ShowWindow`, `GetMessage`, `TranslateMessage`, `DispatchMessage`, `DefWindowProc`, `PostQuitMessage` on WM_DESTROY, and BeginPaint/FillRect/EndPaint on WM_PAINT. (https://learn.microsoft.com/en-us/windows/win32/learnwin32/your-first-windows-program , ms.date 2021-09-10)
- The WNDCLASSEXW form with `cbSize`, `hIcon = LoadIcon(hInstance, MAKEINTRESOURCE(IDI_...))`, `hCursor = LoadCursor(nullptr, IDC_ARROW)`, `hbrBackground = (HBRUSH)(COLOR_WINDOW+1)`, `lpszMenuName = MAKEINTRESOURCEW(...)`, `hIconSm`, followed by `RegisterClassExW`, then `CreateWindowW`, `ShowWindow`, `UpdateWindow`, and a loop with `GetMessage` / `TranslateAccelerator` / `TranslateMessage` / `DispatchMessage`. (https://learn.microsoft.com/en-us/windows/win32/gdi/capturing-an-image , ms.date 2020-12-03)
- RegisterClassExW: takes a `WNDCLASSEXW*`, returns an ATOM, zero on failure. Classes registered by an application are unregistered at termination; classes registered by a DLL are not unregistered on unload and the DLL must unregister them itself. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerclassexw , ms.date 2018-12-05)
- CreateWindowExW: `hWndParent`, `hMenu`, `hInstance`, `lpParam` (delivered in `CREATESTRUCT` via WM_CREATE). CW_USEDEFAULT is valid only for overlapped windows. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-createwindowexw , ms.date 2018-12-05, updated 2025-07-08)
- ShowWindow: the first call should pass WinMain's nCmdShow, unless the launcher supplied STARTUPINFO (then the value is ignored). Later calls use the SW_ list. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-showwindow , ms.date 2023-06-06)
- UpdateWindow: sends WM_PAINT directly to the window procedure, bypassing the queue, only if the update region is non-empty. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-updatewindow , ms.date 2018-12-05)
- InvalidateRect(hWnd, lpRect, bErase): adds to the update region; WM_PAINT is sent later when the queue has no other messages for the window. bErase TRUE erases on BeginPaint. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-invalidaterect , ms.date 2018-12-05)
- GetMessage / PeekMessage / TranslateMessage / DispatchMessage: the standard loop; GetMessage returns -1 on error and 0 on WM_QUIT. TranslateMessage is required for WM_CHAR. (https://learn.microsoft.com/en-us/windows/win32/winmsg/about-messages-and-message-queues , ms.date 2025-07-14)
- PeekMessageW(lpMsg, hWnd, min, max, PM_REMOVE|PM_NOREMOVE|PM_NOYIELD). PM_QS_* flags select classes of messages. PeekMessage always returns WM_QUIT. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-peekmessagew , ms.date 2018-12-05)
- PostQuitMessage(nExitCode): posts WM_QUIT and returns immediately; the exit code becomes wParam of WM_QUIT. Typically called from WM_DESTROY. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-postquitmessage , ms.date 2018-12-05, updated 2025-08-27)
- DefWindowProc on WM_CLOSE calls DestroyWindow; a handler that returns 0 without DestroyWindow keeps the window open. (https://learn.microsoft.com/en-us/windows/win32/learnwin32/closing-the-window , ms.date 2018-05-31)
- DestroyWindow: documented only through the WM_CLOSE / WM_DESTROY flow above; WM_DESTROY is sent after the window is removed from the screen and before children are destroyed. (same page)
- MessageBoxW(hWnd, lpText, lpCaption, uType): modal; NULL hWnd = no owner; NULL caption defaults to "Error"; return IDOK/IDCANCEL/IDYES/... ; MB_ICONQUESTION is no longer recommended. Its listed pages say MessageBox can yield control (see Q3 deadlock list). (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-messageboxw , ms.date 2022-08-02)
- LoadCursorW(NULL, IDC_ARROW): with NULL instance, loads a predefined cursor by IDC_ name. Marked as superseded by LoadImage (LR_DEFAULTSIZE | LR_SHARED). Page notes DPI virtualization does not apply. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-loadcursorw , ms.date 2018-12-05)
- LoadIconW: loads only icons whose size matches SM_CXICON/SM_CYICON; use LoadImage for other sizes. Also superseded by LoadImage. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-loadiconw , ms.date 2018-12-05)
- GetSystemMetrics(nIndex): returns pixels; the page states it is NOT DPI aware and should not be used from a per-monitor DPI-aware thread; use GetSystemMetricsForDpi. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getsystemmetrics , ms.date 2018-12-05, updated 2025-07-01)
- SetTimer(hWnd, nIDEvent, uElapse, lpTimerFunc): hWnd must be owned by the calling thread. uElapse is clamped to USER_TIMER_MINIMUM (0x0A = 10 ms) and USER_TIMER_MAXIMUM (0x7FFFFFFF). NULL lpTimerFunc means WM_TIMER is posted with hwnd = the hWnd argument. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-settimer , ms.date 2018-12-05, updated 2025-07-01)
- The SetTimer page also says to set UOI_TIMERPROC_EXCEPTION_SUPPRESSION to false via SetUserObjectInformationW before using timers (security note). Not investigated further.

UNVERIFIED for Q1 (page not opened): DestroyWindow's own page, GetClientRect, DefWindowProcW's own page, GetMessageW's own page, TranslateMessage's and DispatchMessage's own pages (their behaviour is taken from the message-loop text above).

---

## Q2. Message order on CreateWindowEx + ShowWindow

### What Microsoft documents per message

- CreateWindowEx: "The CreateWindowEx function sends WM_NCCREATE, WM_NCCALCSIZE, and WM_CREATE messages to the window being created." (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-createwindowexw , 2018-12-05)
- WM_NCCREATE: sent before WM_CREATE. Return TRUE to continue; FALSE makes CreateWindow return NULL. (https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-nccreate , ms.date 2025-07-14)
- WM_CREATE: sent before CreateWindowEx returns and "after the window is created, but before the window becomes visible". Return 0 to continue; -1 destroys the window and CreateWindowEx returns NULL. lParam is a CREATESTRUCT pointer. (https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-create , ms.date 2025-07-14)
- WM_SHOWWINDOW: "If a window has the WS_VISIBLE style when it is created, the window receives this message after it is created, but before it is displayed. A window also receives this message when its visibility state is changed by the ShowWindow or ShowOwnedPopups function." lParam is 0 when caused by ShowWindow. (https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-showwindow , ms.date 2025-07-14)
- **Surprise:** the same WM_SHOWWINDOW page says the message is NOT sent "When the SW_SHOWNORMAL flag is specified in the call to the ShowWindow function", and not for a top-level overlapped window created with WS_MAXIMIZE or WS_MINIMIZE. So a typical `ShowWindow(hwnd, SW_SHOWNORMAL)` does not produce WM_SHOWWINDOW. Your planned sequence assumes it does. (same page)
- WM_WINDOWPOSCHANGED: sent after SetWindowPos or another window-management function changes size, position or Z order. DefWindowProc sends WM_SIZE and WM_MOVE from it; if the app handles WM_WINDOWPOSCHANGED without calling DefWindowProc, WM_SIZE/WM_MOVE are not sent. (https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-windowposchanged , ms.date 2025-07-14)
- WM_ACTIVATEAPP: sent to the app whose window is being activated and to the app being deactivated, only when the window belongs to a different app than the active one. wParam TRUE = activating; lParam = thread id of the other window's owner. (https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-activateapp , ms.date 2025-07-14)
- WM_ERASEBKGND: sent when the background must be erased. DefWindowProc erases with hbrBackground; return nonzero if erased. BeginPaint sends it when the update region is marked for erasing. (https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-erasebkgnd , ms.date 2025-07-14; https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-beginpaint , ms.date 2018-12-05, updated 2025-07-01)
- WM_PAINT: "The system sends this message when there are no other messages in the application's message queue." Generated by the system; must not be sent by applications. DefWindowProc may send WM_NCPAINT and WM_ERASEBKGND while handling it. Multiple WM_PAINTs for a window are merged. (https://learn.microsoft.com/en-us/windows/win32/gdi/wm-paint , ms.date 2018-05-31, updated 2023-06-21)
- WM_NCPAINT and WM_ERASEBKGND are both listed as painting messages. (https://learn.microsoft.com/en-us/windows/win32/gdi/painting-and-drawing-messages , ms.date 2018-05-31)
- WM_ACTIVATE, WM_SETFOCUS, WM_NCACTIVATE, WM_NCCALCSIZE, WM_GETMINMAXINFO, WM_SIZE, WM_MOVE, WM_NCPAINT: their own pages were not readable (WM_ACTIVATE returned 404). See UNVERIFIED.
- Nonqueued examples given by the messages overview: "when the user activates a new application window, the system sends the window a series of messages, including WM_ACTIVATE, WM_SETFOCUS, and WM_SETCURSOR"; and WM_WINDOWPOSCHANGED after SetWindowPos. (https://learn.microsoft.com/en-us/windows/win32/winmsg/about-messages-and-message-queues , ms.date 2025-07-14)

### The full sequence

- Microsoft does not publish one authoritative ordered list for CreateWindowEx + ShowWindow in the pages I could read. The ordering you listed (WM_GETMINMAXINFO first, then WM_NCCREATE ... WM_PAINT) is UNVERIFIED as a whole. Only the relative orders below are documented:
  - NCCREATE -> NCCALCSIZE -> CREATE (CreateWindowEx remarks).
  - CREATE is before "visible" (WM_CREATE page).
  - WM_SHOWWINDOW follows creation and precedes display when WS_VISIBLE is set (WM_SHOWWINDOW page), but is not sent for SW_SHOWNORMAL (see surprise above).
  - WM_PAINT comes last in the sense that it is posted/sent only when the queue is otherwise empty (WM_PAINT page, PeekMessage remarks).
- Observed order on real builds: UNVERIFIED (I did not run a Windows build or read a trace; no observed-trace page was opened).

### Sent vs posted vs queued

- Queued (posted to thread queue): input (mouse/keyboard), WM_TIMER, WM_PAINT, WM_QUIT; these are kept until the queue has no other message. Other posted messages are FIFO at the end of the queue. Multiple WM_PAINTs for one window are combined. (https://learn.microsoft.com/en-us/windows/win32/winmsg/about-messages-and-message-queues , 2025-07-14)
- Nonqueued (sent directly to the window procedure): most others, including WM_ACTIVATE, WM_SETFOCUS, WM_WINDOWPOSCHANGED, and anything from SendMessage. (same page)
- PeekMessage documents the processing order when no filter is given: (1) sent messages, (2) posted messages, (3) input (hardware) messages and system internal events, (4) sent messages again, (5) WM_PAINT, (6) WM_TIMER. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-peekmessagew , 2018-12-05)
- PostMessage can fail when the queue is full; check the return value and repost. (https://learn.microsoft.com/en-us/windows/win32/winmsg/about-messages-and-message-queues , 2025-07-14)

### WM_PAINT and WM_TIMER low priority

- WM_TIMER: "a low-priority message. The GetMessage and PeekMessage functions post this message only when no other higher-priority messages are in the thread's message queue." Return 0 if handled. (https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-timer , ms.date 2025-07-14)
- WM_PAINT with the WM_TIMER priority rule from the messages overview (both kept until queue empty). (https://learn.microsoft.com/en-us/windows/win32/winmsg/about-messages-and-message-queues)
- InvalidateRect: invalid areas accumulate until the next WM_PAINT or ValidateRect; a WM_PAINT is sent when the update region is non-empty and no other messages for the window are queued. (InvalidateRect page, 2018-12-05)
- RedrawWindow with RDW_INTERNALPAINT can produce WM_PAINT with no update region; check with GetUpdateRect. (WM_PAINT page)

---

## Q3. Threading model

- The system keeps one system message queue plus one thread-specific queue per GUI thread. A thread gets a queue only on its first USER call; non-GUI threads have none. (https://learn.microsoft.com/en-us/windows/win32/winmsg/about-messages-and-message-queues , 2025-07-14)
- Input is routed by the system to the queue of the thread that created the destination window. (same page)
- Each window's procedure runs on the thread that created the window (implied by the routing text above, and by SendMessage: "If the specified window was created by the calling thread, the window procedure is called immediately as a subroutine"). (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-sendmessage , ms.date 2022-08-02)
- SendMessage across threads: "The system switches to that thread and calls the appropriate window procedure. Messages sent between threads are processed only when the receiving thread executes message retrieval code. The sending thread is blocked until the receiving thread processes the message. However, the sending thread will process incoming nonqueued messages while waiting." Use SendMessageTimeout with SMTO_BLOCK to prevent the latter. (SendMessage page)
- SendMessage is subject to UIPI: "The thread of a process can send messages only to message queues of threads in processes of lesser or equal integrity level." Blocked messages set last error 5 (access denied). (SendMessage page)
- SendMessage marshalling: "The system only does marshalling for system messages (those in the range 0 to WM_USER-1). To send other messages (those >= WM_USER) to another process, you must do custom marshalling." (SendMessage page)
- Deadlock list: a thread that calls any of DialogBox*, GetMessage, MessageBox, PeekMessage, SendMessage can yield control, and a sender waiting on a thread attached to the same queue can deadlock. Use InSendMessage / InSendMessageEx, and ReplyMessage before yielding, or SendMessageTimeout / SendNotifyMessage. (https://learn.microsoft.com/en-us/windows/win32/winmsg/about-messages-and-message-queues , 2025-07-14)
- PostMessage / PostThreadMessage: post to a window's thread queue or to a thread queue (NULL hWnd). (same page)
- WaitMessage: suspends until a message is placed in the thread queue. (same page)
- MsgWaitForMultipleObjects(nCount, pHandles, fWaitAll, dwMilliseconds, dwWakeMask): "If this occurs [returns WAIT_OBJECT_0 + nCount on input or system event], call GetMessage or PeekMessage to process the system event before trying the call again." It can return WAIT_OBJECT_0+nCount even with dwWakeMask 0 when a system event (for example foreground activation) needs the thread. It does not return again for input that has already been checked by GetMessage/PeekMessage until new input arrives. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-msgwaitformultipleobjects , ms.date 2018-12-05, updated 2024-08-22)
- Warning from the same page: with fWaitAll TRUE, a thread that creates windows will deadlock without a timeout, because window threads must pump messages. (same page)
- Timer note: SetTimer(hWnd) requires hWnd owned by the calling thread (SetTimer page).

---

## Q4. GDI minimum

- BeginPaint(hWnd, &ps): returns a DC; clips the DC to the update region; sends WM_ERASEBKGND if erase is needed; hides the caret if it is in the paint area; uses the class background brush if present. Each call needs EndPaint. Call only in response to WM_PAINT. The DC output is in physical pixels ("DPI Virtualization: This API does not participate..."). (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-beginpaint , 2018-12-05, updated 2025-07-01)
- PAINTSTRUCT fields (hdc, fErase, rcPaint, ...): used in the hello-window samples (FillRect with &ps.rcPaint). Full PAINTSTRUCT page not opened; fields beyond rcPaint are UNVERIFIED.
- GetDC / ReleaseDC / GetDC(NULL) for screen: used in the capture sample (GetDC(NULL), GetDC(hWnd), ReleaseDC(NULL, ...), ReleaseDC(hWnd, ...)). (https://learn.microsoft.com/en-us/windows/win32/gdi/capturing-an-image , 2020-12-03)
- CreateCompatibleDC / CreateCompatibleBitmap / SelectObject / BitBlt / GetDIBits / DeleteObject: used together in the capture sample. (same page)
- BitBlt(hdc, x, y, cx, cy, hdcSrc, x1, y1, rop): only the destination is clipped; source and destination DCs must be the same device (BitBlt returns an error otherwise; use GetDIBits + SetDIBits / StretchDIBits). rop list: SRCCOPY, SRCAND, SRCPAINT, SRCINVERT, SRCERASE, NOTSRCCOPY, NOTSRCERASE, MERGECOPY, MERGEPAINT, PATCOPY, PATPAINT, PATINVERT, DSTINVERT, BLACKNESS, WHITENESS, plus CAPTUREBLT. (https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-bitblt , 2018-12-05, updated 2024-02-22)
- StretchDIBits(hdc, xDest, yDest, DestWidth, DestHeight, xSrc, ySrc, SrcWidth, SrcHeight, lpBits, lpbmi, iUsage, rop): iUsage = DIB_RGB_COLORS or DIB_PAL_COLORS; returns scan lines copied (may be negative for mirroring); a negative biHeight means top-down DIB; a bottom-up DIB's origin is lower-left. JPEG/PNG sources need DIB_RGB_COLORS and SRCCOPY. (https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-stretchdibits , 2018-12-05, updated 2024-02-22)
- CreateDIBSection(hdc, pbmi, usage, &pvBits, hSection, offset): returns HBITMAP and a pointer to the bits. hSection NULL = system allocates; you cannot get a handle to that memory later (dshSection = NULL). hSection non-NULL must come from CreateFileMapping with PAGE_READWRITE or PAGE_WRITECOPY; read-only is not supported. biXPelsPerMeter / biYPelsPerMeter ignored. Call GdiFlush before touching bits drawn by GDI; the same applies to SetDIBits. Not color-managed. Cannot be pasted between applications. (https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-createdibsection , 2018-12-05, updated 2024-02-22)
- BITMAPINFOHEADER: referenced by BITMAPINFO in CreateDIBSection and StretchDIBits; the capture sample fills biSize, biWidth, biHeight, biPlanes=1, biBitCount=32, biCompression=BI_RGB. (capture page)
- GetStockObject(i): returns HGDIOBJ or NULL. Stock values documented (https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-getstockobject , 2018-12-05, updated 2024-02-22):
  - Brushes: BLACK_BRUSH, DKGRAY_BRUSH, DC_BRUSH (default white; set with SetDCBrushColor), GRAY_BRUSH, HOLLOW_BRUSH (= NULL_BRUSH), LTGRAY_BRUSH, NULL_BRUSH, WHITE_BRUSH.
  - Pens: BLACK_PEN, DC_PEN (default black; SetDCPenColor), NULL_PEN, WHITE_PEN.
  - Fonts: ANSI_FIXED_FONT, ANSI_VAR_FONT, DEVICE_DEFAULT_FONT, DEFAULT_GUI_FONT (page says Tahoma), OEM_FIXED_FONT, SYSTEM_FONT (page says Tahoma), SYSTEM_FIXED_FONT (16-bit compatibility only).
  - Palette: DEFAULT_PALETTE.
  - Remarks: MS does not recommend DEFAULT_GUI_FONT or SYSTEM_FONT for dialog/window fonts; use SystemParametersInfo(SPI_GETNONCLIENTMETRICS). Gray stock brushes only in CS_HREDRAW|CS_VREDRAW windows. Stock objects need no DeleteObject.
- Not fetched (UNVERIFIED): CreateSolidBrush, CreateFontW / CreateFontIndirectW, TextOutW, DrawTextW (its page returned 404), FillRect, SelectObject and DeleteObject own pages. The FillRect use in the WM_PAINT sample is confirmed (Module 1 page).

---

## Q5. Resources

### PE .rsrc layout (Microsoft PE spec)

Source: https://learn.microsoft.com/en-us/windows/win32/debug/pe-format (page date not seen in the part I read; the section text is the .rsrc section).

- Three-level tree by convention: Type -> Name -> Language. Each directory table is followed by directory entries. A leaf is a data description.
- Resource Directory Table (16 bytes): Characteristics (4, reserved 0), TimeDateStamp (4), MajorVersion (2), MinorVersion (2), NumberOfNameEntries (2), NumberOfIdEntries (2). Name entries come before ID entries.
- Resource Directory Entry (8 bytes): Name (4) is either a name offset (string) or an integer ID; OffsetToData (4): high bit 0 = Data Entry offset (leaf), high bit 1 = Subdirectory offset (lower 31 bits point to the next table). Offsets are relative to the start of the resource directory (the IMAGE_DIRECTORY_ENTRY_RESOURCE data directory). Entries are sorted: names by case-sensitive string, IDs numerically.
- Resource Directory String: 2-byte length, then word-aligned Unicode string; stored after the entries and before the data.
- Resource Data Entry (16 bytes): Data RVA (4), Size (4), Codepage (4, usually Unicode), Reserved (4, must be 0).
- The page does not say in words which high bit of the Name field marks a string offset. UNVERIFIED (I recall the high bit = name string; not confirmed on the page).

### Predefined types (Resource Types page, ms.date 2026-08-28)

Source: https://learn.microsoft.com/en-us/windows/win32/menurc/resource-types

- RT_CURSOR 1, RT_BITMAP 2, RT_ICON 3, RT_MENU 4, RT_DIALOG 5, RT_STRING 6, RT_FONTDIR 7, RT_FONT 8, RT_ACCELERATOR 9, RT_RCDATA 10, RT_MESSAGETABLE 11, RT_GROUP_CURSOR = RT_CURSOR + 11 (12), RT_GROUP_ICON = RT_ICON + 11 (14), RT_VERSION 16, RT_DLGINCLUDE 17, RT_PLUGPLAY 19, RT_VXD 20, RT_ANICURSOR 21, RT_ANIICON 22, RT_HTML 23, RT_MANIFEST 24.
- String tables: stored in blocks of 16 length-prefixed strings. ID X goes in block (X div 16) + 1 at index X mod 16. Empty slots are zero-length strings. EnumResourceNames for RT_STRING returns blocks, not IDs.

### LoadStringW

- LoadStringW(hInstance, uID, lpBuffer, cchBufferMax): copies and NUL-terminates when cchBufferMax > 0; with cchBufferMax = 0 returns a read-only pointer (buffer must be a pointer-sized variable) and the length. Returns chars copied (excluding NUL), or 0 if the string does not exist. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-loadstringw , ms.date 2018-12-05, updated 2025-07-01)

### Dialogs from templates

- DialogBoxParamW(hInstance, lpTemplateName, hWndParent, lpDialogFunc, dwInitParam): creates the dialog with CreateWindowEx, sends WM_INITDIALOG (and WM_SETFONT when DS_SETFONT or DS_SHELLFONT is set), displays it regardless of WS_VISIBLE, disables the owner, runs its own modal message loop, and returns the nResult passed to EndDialog. Returns 0 if hWndParent is invalid, -1 for other failures. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-dialogboxparamw , ms.date 2018-12-05, updated 2024-11-20)
- DLGTEMPLATEEX (https://learn.microsoft.com/en-us/windows/win32/dlgbox/dlgtemplateex , ms.date 2018-05-31, updated 2020-12-11):
  - Header: dlgVer (WORD, must be 1), signature (WORD, 0xFFFF = extended; any other value = standard DLGTEMPLATE), helpID (DWORD), exStyle, style (DWORD), cDlgItems (WORD), x, y, cx, cy (short, dialog units), menu (sz_Or_Ord), windowClass (sz_Or_Ord), title (WCHAR[]).
  - If style has DS_SETFONT or DS_SHELLFONT: pointsize (WORD), weight (WORD; changed to FW_NORMAL by the system), italic (BYTE), charset (BYTE), typeface (WCHAR[]).
  - Each DLGITEMTEMPLATEEX must be DWORD-aligned; the first one follows the typeface string (if DS_SETFONT) or the title string.
  - menu, windowClass, title, typeface arrays are WORD-aligned; strings must be Unicode.
  - x/y/cx/cy are dialog units; convert with MapDialogRect.
- DLGTEMPLATE (non-EX) and DLGITEMTEMPLATE page: the learn.microsoft.com URL I tried returned 404; their field layouts are UNVERIFIED here.
- DIALOGEX / DIALOG resource-script syntax: only found in older MSDN mirror results (search snippet). Not opened. Treat as UNVERIFIED.

### Manifest (RT_MANIFEST 24) and comctl32 v6

- Enabling visual styles requires a manifest dependency on Microsoft.Windows.Common-Controls, version 6.0.0.0, publicKeyToken 6595b64144ccf1df, and the manifest can be embedded as resource ID CREATEPROCESS_MANIFEST_RESOURCE_ID (RT_MANIFEST) or placed as `<exe>.manifest` beside the exe; the file-system copy takes precedence over the resource. (https://learn.microsoft.com/en-us/windows/win32/controls/cookbook-overview , ms.date 2018-05-31, updated 2025-05-19)
- ComCtl32 v6 is "not redistributable... available only when your application is running on a version of Windows that contains it." Applications still need InitCommonControls and the manifest. Without the manifest, applications get comctl32 v5 and the classic look. (same page)
- For DLLs / plug-ins, define ISOLATION_AWARE_ENABLED before windows.h. (same page)
- Do not link UxTheme.lib directly (the page lists this as a compatibility item). (same page)
- SetWindowTheme(hwnd, L" ", L" ") turns visual styles off for a control. SetWindowRgn non-NULL on a top-level window turns visual styles off for it. (same page)
- The phrase "activation context" does not appear in the cookbook page I read. UNVERIFIED for the mechanism; the manifest-to-activation-context link is from general knowledge.

---

## Q6. Win32k split and the user-space window server plan

- Microsoft's documented hook into this: PROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY, DisallowWin32kSystemCalls: "When set to 1, the process is not permitted to perform GUI system calls." Min client Windows 8. (https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-process_mitigation_system_call_disable_policy , ms.date 2018-12-05). Same page: AuditDisallowWin32kSystemCalls exists; DisallowFsctlSystemCalls is a separate bit.
- The page does not name win32u.dll or NtUser*/NtGdi* stubs. My understanding that user32/gdi32 call win32u.dll (NtUser*/NtGdi*) is UNVERIFIED against a Microsoft page.
- Syscall numbers: a community table of win32k.sys syscalls by Mateusz "j00ru" Jurczyk (https://j00ru.vexillium.org/win32k_syscalls , undated; covers NT 4.0 through Windows 10, x86 only, refers to WIN32K.SYS, not win32u.dll). Per-build numbers are not visible on the page I read. Not a Microsoft source. Syscall numbers change per build; treat any table as build-specific (UNVERIFIED for Windows 11 numbers).
- A search pointed at hfiref0x/SyscallTables for per-build win32k and win32u tables (Windows 11 22H2 to 24H2). Not opened; UNVERIFIED.

Hard parts for a user-space window server (from Microsoft pages):
1. Synchronous cross-thread/cross-process send: SendMessage blocks the sender and processes its nonqueued messages while waiting; deadlock risk when the receiver yields (dialogs, MessageBox, GetMessage). Use SendMessageTimeout / SendNotifyMessage or InSendMessage checks. (SendMessage page; messages overview "Message Deadlocks")
2. Marshalling: only system messages below WM_USER are marshalled by the system; app messages >= WM_USER need your own marshalling across processes. Pointer-carrying messages (e.g. WM_SETTEXT, WM_COPYDATA) need explicit handling. (SendMessage page)
3. Global hooks: "A global hook procedure can be called in the context of any application in the same desktop ... so the procedure must be in a separate DLL module." Microsoft says use global hooks "only for debugging purposes". (https://learn.microsoft.com/en-us/windows/win32/winmsg/about-hooks , ms.date 2025-09-15). Subclassing does not work for messages sent between processes (WH_CALLWNDPROCRET text, same page).
4. Journal hooks (WH_JOURNALPLAYBACK / RECORD) are "unsupported starting in Windows 11 and will be removed in a future release"; Microsoft recommends SendInput. (same page)
5. UIPI: a message from a lower integrity process is blocked unless allowed by ChangeWindowMessageFilterEx (per window) or ChangeWindowMessageFilter (per process). MSGFLT_ALLOW/DISALLOW/RESET. Messages below WM_USER cannot be changed by the filter. (https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-changewindowmessagefilterex , ms.date 2018-12-05)
6. Window handles: the messages overview says a thread's queue receives messages for windows it created; handles are dispatched by the system per thread. The docs I read do not state that an HWND is valid across processes. Cross-process HWND use (SetParent, CreateWindow with a cross-process parent) is covered only by the DPI page (see Q7). UNVERIFIED for general cross-process handle semantics.
7. Broadcasts: HWND_BROADCAST sends to all top-level windows; apps should use RegisterWindowMessage for unique IDs (SendMessage page; messages overview says RegisterWindowMessage IDs are system-unique in 0xC000-0xFFFF).
8. Responsiveness: a top-level window that does not pump messages for several seconds is shown as a ghost window by the system; the ghost has the same Z order, size and visuals and only move/resize/close work. (messages overview, 2025-07-14). The compositor must keep the window server responsive, or hung-window semantics must be designed in.
9. Message-only windows (HWND_MESSAGE parent) exist for CreateWindowEx (CreateWindowEx page, 2018/2025).

---

## Q7. DPI awareness and comctl32 v6

Source: https://learn.microsoft.com/en-us/windows/win32/hidpi/high-dpi-desktop-application-development-on-windows (ms.date 2026-09-10, updated 2026-09-10).

- DPI unaware: renders at 96 DPI; Windows bitmap-stretches the window (blurry).
- System aware: all displays use the primary display's DPI at sign-in; bitmap-stretched elsewhere.
- Per-Monitor (PM, Windows 8.1): top-level HWND notified of DPI change; no DPI scaling of UI; "very limited".
- Per-Monitor V2 (PMv2, Windows 10 1703): top-level and child HWNDs get WM_DPICHANGED; Windows auto-scales non-client area, theme-drawn bitmaps in comctl32 v6 controls, and dialogs created with CreateDialog. Recommended mode. Other controls need the app to lay out itself.
- Mark the process with an application manifest (or other method per framework). The page says "by setting one of the following available DPI awareness modes": the manifest is the usual route. Exact manifest XML for dpiAware / dpiAwareness: UNVERIFIED (the page refers to the manifest without quoting the element).
- WM_DPICHANGED: use the suggested rectangle; WM_GETDPISCALEDSIZE for a custom size. (same page, Common Pitfalls)
- DPI-aware API pairs (same page): GetSystemMetrics -> GetSystemMetricsForDpi; AdjustWindowRectEx -> AdjustWindowRectExForDpi; SystemParametersInfo -> SystemParametersInfoForDpi; GetDpiForMonitor -> GetDpiForWindow.
- Mixed mode: SetThreadDpiAwarenessContext can set the awareness of a top-level window's creation (since Windows 10 1607); child windows must match the parent.
- Forced reset: CreateWindow with a parent of different awareness (cross-process) resets the caller's process awareness on Windows 8.1 and on 1703+; SetParent across awareness modes fails on 1703+ (ERROR_INVALID_STATE in-process). (same page, table)
- Virtualization: system APIs called from a DPI-unaware or system-aware thread may return virtualized values; the page says this is not well documented. (same page)
- Per-API DPI notes: GetSystemMetrics not DPI aware (2018/2025 page); BeginPaint returns physical pixels (BeginPaint page); LoadCursorW not affected by DPI (LoadCursorW page); PeekMessage output is in the mode of the target window (PeekMessage page); LoadIcon only loads SM_CXICON-sized icons (LoadIconW page).
- Windows 11 22000+: SetThreadCursorCreationScaling for in-memory cursors (same page).

---

## Q8. Public data on which user32/gdi32 functions simple apps import most

- Not found. The searches turned up no published per-function frequency table for user32/gdi32 in ordinary GUI apps.
- A 2013 arXiv malware-detection paper (https://arxiv.org/pdf/1308.2831) appeared in results with a DLL-level import-frequency ranking (kernel32 first, user32 second, gdi32 fourth). I did not open it, so the ranking is UNVERIFIED and DLL-level only.
- A Malpedia API-usage page (https://malpedia.caad.fkie.fraunhofer.de/stats/api_usage) appeared; not opened. UNVERIFIED.
- Geoff Chappell's comctl32 usage notes (https://www.geoffchappell.com/studies/windows/shell/comctl32/usage/index.htm) appeared; not opened. Relevant only to comctl32 imports.
- Practical alternative: measure it yourself on the Mac corpus or on a Windows-PE corpus (count IMPORT names per PE). Not done here.

---

## Current best practices (from the pages read)

- Message loop: GetMessage, TranslateMessage, DispatchMessage; handle WM_DESTROY with PostQuitMessage; return 0 after handling, DefWindowProc otherwise. (Module 1; About messages)
- Paint only in WM_PAINT between BeginPaint and EndPaint; invalidate with InvalidateRect; do not send WM_PAINT yourself (WM_PAINT page says the system generates it).
- Use DefWindowProc for anything unhandled; the window procedure must not ignore messages silently.
- Use SendMessageTimeout / SendNotifyMessage or InSendMessage checks in cross-thread paths to avoid deadlock.
- Stock brushes and fonts need no DeleteObject. Use SPI_GETNONCLIENTMETRICS for the UI font.
- Use LoadImage instead of LoadIcon / LoadCursor when sizes or DPI matter.
- Use PMv2 with a manifest, GetDpiForWindow, and the *ForDpi metric functions.
- Declare comctl32 v6 via manifest; the manifest can be an RT_MANIFEST resource.

## Breaking changes / gotchas

- WM_SHOWWINDOW is not sent for SW_SHOWNORMAL (WM_SHOWWINDOW page). Your planned sequence is wrong for the common call.
- PeekMessage / GetMessage processing order is documented; a hung thread yields a ghost window after several seconds.
- MsgWaitForMultipleObjects can return for system events with dwWakeMask 0; with fWaitAll TRUE a window-owning thread can deadlock.
- Journal hooks removed in Windows 11 (unsupported now; will be removed).
- Global hooks: DLL-only, debugging-only per Microsoft.
- SendMessage >= WM_USER needs custom marshalling across processes.
- Cross-awareness CreateWindow/SetParent can reset the process DPI mode.
- DEFAULT_GUI_FONT / SYSTEM_FONT are "not recommended" for window fonts.
- MB_ICONQUESTION not recommended.
- GetSystemMetrics not DPI-aware in per-monitor threads.
- win32k lockdown: DisallowWin32kSystemCalls blocks GUI syscalls. Useful for testing a sandboxed build of the C2O user-space path.
- j00ru table is x86 NT-10 only and not authoritative for win32u numbers.

## Unverified

- Full ordering of CreateWindowEx + ShowWindow messages (including WM_GETMINMAXINFO first, WM_NCACTIVATE, WM_ACTIVATE, WM_SETFOCUS, WM_NCPAINT, WM_SIZE, WM_MOVE placements). Only partial order is documented. Observed sequence not checked.
- WM_ACTIVATE, WM_NCCALCSIZE, WM_GETMINMAXINFO, WM_NCACTIVATE, WM_SETFOCUS, WM_SIZE, WM_MOVE, WM_NCPAINT own pages (WM_ACTIVATE returned 404; others not fetched).
- That user32/gdi32 forward to win32u.dll NtUser*/NtGdi* stubs (no Microsoft page read that says so).
- Syscall numbers per Windows build (none read from an authoritative source).
- CreateSolidBrush, CreateFontW, TextOutW, DrawTextW (404), FillRect, SelectObject, DeleteObject, GetDC, ReleaseDC, EndPaint, DestroyWindow, DefWindowProcW, GetClientRect own pages.
- DLGTEMPLATE (non-EX) and DLGITEMTEMPLATE layouts (URL returned 404).
- High bit used in the PE resource Name field (string vs ID).
- PE .rsrc page date (not shown in the portion read).
- Manifest dpiAware / dpiAwareness XML element names.
- "Activation context" mechanism behind comctl32 v6 manifests.
- Public per-function import frequency for user32/gdi32 (none found).
- Window handle validity across processes (no MS page read that states it).

## Sources

| Title | URL | Page date (ms.date / updated) | What it gave |
|---|---|---|---|
| About Messages and Message Queues | https://learn.microsoft.com/en-us/windows/win32/winmsg/about-messages-and-message-queues | 2025-07-14 / 2025-07-16 | Queues per thread, queued vs nonqueued, posted vs sent, WM_PAINT/WM_TIMER/WM_QUIT priority, message loop, deadlock list, ghost window |
| Module 1. Your First Windows Program | https://learn.microsoft.com/en-us/windows/win32/learnwin32/your-first-windows-program | 2021-09-10 / 2025-04-15 | Hello-window sample, function list, WM_PAINT with BeginPaint/FillRect/EndPaint |
| Closing the Window | https://learn.microsoft.com/en-us/windows/win32/learnwin32/closing-the-window | 2018-05-31 / 2025-03-13 | WM_CLOSE -> DestroyWindow, WM_DESTROY -> PostQuitMessage |
| CreateWindowExW | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-createwindowexw | 2018-12-05 / 2025-07-08 | Creation messages NCCREATE, NCCALCSIZE, CREATE; parameters; CW_USEDEFAULT rules |
| WM_NCCREATE | https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-nccreate | 2025-07-14 | Sent before WM_CREATE; FALSE fails creation |
| WM_CREATE | https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-create | 2025-07-14 | Sent before visible; -1 destroys window |
| WM_SHOWWINDOW | https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-showwindow | 2025-07-14 | Sent after create/before display with WS_VISIBLE; not sent for SW_SHOWNORMAL |
| WM_WINDOWPOSCHANGED | https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-windowposchanged | 2025-07-14 | DefWindowProc sends WM_SIZE and WM_MOVE |
| WM_ACTIVATEAPP | https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-activateapp | 2025-07-14 | Cross-app activation semantics |
| WM_ERASEBKGND | https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-erasebkgnd | 2025-07-14 | Erase rules, fErase, DefWindowProc behaviour |
| WM_TIMER | https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-timer | 2025-07-14 | Low priority; GetMessage/PeekMessage post it |
| WM_PAINT | https://learn.microsoft.com/en-us/windows/win32/gdi/wm-paint | 2018-05-31 / 2023-06-21 | System-generated; sent when queue empty; UpdateWindow, RedrawWindow, internal paint |
| Painting and Drawing Messages | https://learn.microsoft.com/en-us/windows/win32/gdi/painting-and-drawing-messages | 2018-05-31 / 2025-03-11 | List of paint-related messages |
| BeginPaint | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-beginpaint | 2018-12-05 / 2025-07-01 | Clipping, WM_ERASEBKGND, caret, physical pixels |
| InvalidateRect | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-invalidaterect | 2018-12-05 / 2025-07-01 | Update region accumulation; WM_PAINT when queue empty |
| UpdateWindow | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-updatewindow | 2018-12-05 / 2025-07-01 | Sends WM_PAINT directly, bypassing queue |
| ShowWindow | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-showwindow | 2023-06-06 | nCmdShow rules, STARTUPINFO |
| PeekMessageW | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-peekmessagew | 2018-12-05 / 2025-07-01 | PM_* flags; documented processing order sent/posted/input/sent/paint/timer |
| PostQuitMessage | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-postquitmessage | 2018-12-05 / 2025-08-27 | WM_QUIT posting |
| SendMessage | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-sendmessage | 2022-08-02 / 2024-02-22 | Blocking, cross-thread, nonqueued processing, UIPI, marshalling below WM_USER |
| SetTimer | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-settimer | 2018-12-05 / 2025-07-01 | hWnd owned by thread; 10 ms minimum; NULL callback posts WM_TIMER |
| MsgWaitForMultipleObjects | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-msgwaitformultipleobjects | 2018-12-05 / 2024-08-22 | Return codes, system-event return, bWaitAll deadlock |
| ChangeWindowMessageFilterEx | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-changewindowmessagefilterex | 2018-12-05 / 2025-07-01 | UIPI filter per window |
| RegisterClassExW | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerclassexw | 2018-12-05 / 2025-07-01 | Class lifetime; DLL class note |
| LoadCursorW | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-loadcursorw | 2018-12-05 / 2025-07-01 | NULL hInstance + IDC_; superseded by LoadImage |
| LoadIconW | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-loadiconw | 2018-12-05 / 2025-07-01 | SM_CXICON size rule; superseded by LoadImage |
| GetSystemMetrics | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getsystemmetrics | 2018-12-05 / 2025-07-01 | Pixel units; not DPI aware; SM_ list |
| MessageBoxW | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-messageboxw | 2022-08-02 / 2024-11-20 | Modal, flags, return codes, MB_ICONQUESTION note |
| DialogBoxParamW | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-dialogboxparamw | 2018-12-05 / 2024-11-20 | Template load, WM_INITDIALOG, own loop, return values |
| DLGTEMPLATEEX | https://learn.microsoft.com/en-us/windows/win32/dlgbox/dlgtemplateex | 2018-05-31 / 2020-12-11 | Extended template header, DS_SETFONT fields, alignment |
| Resource Types | https://learn.microsoft.com/en-us/windows/win32/menurc/resource-types | 2026-08-28 | RT_* numeric values; string block rule |
| LoadStringW | https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-loadstringw | 2018-12-05 / 2025-07-01 | Buffer/pointer modes, return values |
| PE Format | https://learn.microsoft.com/en-us/windows/win32/debug/pe-format | not seen in portion read | .rsrc tables, directory entries (high bit), data entry fields |
| Enabling Visual Styles (cookbook overview) | https://learn.microsoft.com/en-us/windows/win32/controls/cookbook-overview | 2018-05-31 / 2025-05-19 | comctl32 v6 manifest, RT_MANIFEST, file precedence, visual-style off switches |
| High DPI Desktop Application Development on Windows | https://learn.microsoft.com/en-us/windows/win32/hidpi/high-dpi-desktop-application-development-on-windows | 2026-09-10 / 2026-09-10 | DPI modes, PMv2 behaviour, *ForDpi APIs, mixed mode, forced reset table |
| BitBlt | https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-bitblt | 2018-12-05 / 2024-02-22 | rop list, device mismatch, dest-only clipping |
| StretchDIBits | https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-stretchdibits | 2018-12-05 / 2024-02-22 | Parameters, DIB origin, iUsage, JPEG/PNG rules |
| CreateDIBSection | https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-createdibsection | 2018-12-05 / 2024-02-22 | Allocation, hSection rules, GdiFlush, no paste |
| GetStockObject | https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-getstockobject | 2018-12-05 / 2024-02-22 | Full stock list; font remarks; no DeleteObject |
| Capturing an Image | https://learn.microsoft.com/en-us/windows/win32/gdi/capturing-an-image | 2020-12-03 | WNDCLASSEXW sample, GetDC, CreateCompatibleDC/Bitmap, BitBlt, GetDIBits, BITMAPINFOHEADER fields |
| Hooks Overview | https://learn.microsoft.com/en-us/windows/win32/winmsg/about-hooks | 2025-09-15 / 2025-09-15 | Global hooks DLL rule; debugging-only; journal hooks unsupported in Windows 11; CALLWNDPROCRET cross-process subclassing note |
| PROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY | https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-process_mitigation_system_call_disable_policy | 2018-12-05 / 2024-02-22 | DisallowWin32kSystemCalls = no GUI syscalls; min Windows 8 |
| win32k.sys system call table (j00ru) | https://j00ru.vexillium.org/win32k_syscalls | undated | Community table, x86 NT-10, WIN32K.SYS only; not Microsoft; not authoritative for win32u |
| arXiv 1308.2831 (search result only, NOT opened) | https://arxiv.org/pdf/1308.2831 | 2013 (from search) | Unverified DLL-level import ranking; not used as a source |
