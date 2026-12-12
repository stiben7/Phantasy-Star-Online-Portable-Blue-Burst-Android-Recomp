SIG("ADVAPI32.DLL!CryptAcquireContextA", 5) /* BOOL CryptAcquireContextA(HCRYPTPROV * phProv, LPCSTR szContainer, LPCSTR szProvider, DWORD dwProvType, DWORD dwFlags) */
SIG("ADVAPI32.DLL!CryptCreateHash", 5) /* BOOL CryptCreateHash(HCRYPTPROV hProv, ALG_ID Algid, HCRYPTKEY hKey, DWORD dwFlags, HCRYPTHASH * phHash) */
SIG("ADVAPI32.DLL!CryptDeriveKey", 5) /* BOOL CryptDeriveKey(HCRYPTPROV hProv, ALG_ID Algid, HCRYPTHASH hBaseData, DWORD dwFlags, HCRYPTKEY * phKey) */
SIG("ADVAPI32.DLL!CryptDestroyHash", 1) /* BOOL CryptDestroyHash(HCRYPTHASH hHash) */
SIG("ADVAPI32.DLL!CryptDestroyKey", 1) /* BOOL CryptDestroyKey(HCRYPTKEY hKey) */
SIG("ADVAPI32.DLL!CryptEncrypt", 7) /* BOOL CryptEncrypt(HCRYPTKEY hKey, HCRYPTHASH hHash, BOOL Final, DWORD dwFlags, BYTE * pbData, DWORD * pdwDataLen, DWORD dwBufLen) */
SIG("ADVAPI32.DLL!CryptGetHashParam", 5) /* BOOL CryptGetHashParam(HCRYPTHASH hHash, DWORD dwParam, BYTE * pbData, DWORD * pdwDataLen, DWORD dwFlags) */
SIG("ADVAPI32.DLL!CryptHashData", 4) /* BOOL CryptHashData(HCRYPTHASH hHash, BYTE * pbData, DWORD dwDataLen, DWORD dwFlags) */
SIG("ADVAPI32.DLL!CryptImportKey", 6) /* BOOL CryptImportKey(HCRYPTPROV hProv, BYTE * pbData, DWORD dwDataLen, HCRYPTKEY hPubKey, DWORD dwFlags, HCRYPTKEY * phKey) */
SIG("ADVAPI32.DLL!CryptReleaseContext", 2) /* BOOL CryptReleaseContext(HCRYPTPROV hProv, ULONG_PTR dwFlags) */
SIG("ADVAPI32.DLL!CryptVerifySignatureA", 6) /* BOOL CryptVerifySignatureA(HCRYPTHASH hHash, BYTE * pbSignature, DWORD dwSigLen, HCRYPTKEY hPubKey, LPCSTR szDescription, DWORD dwFlags) */
SIG("ADVAPI32.DLL!GetUserNameA", 2) /* BOOL GetUserNameA(LPSTR lpBuffer, LPDWORD pcbBuffer) */
SIG("ADVAPI32.DLL!InitializeSecurityDescriptor", 2) /* BOOL InitializeSecurityDescriptor(PSECURITY_DESCRIPTOR pSecurityDescriptor, DWORD dwRevision) */
SIG("ADVAPI32.DLL!RegCloseKey", 1) /* LSTATUS RegCloseKey(HKEY hKey) */
SIG("ADVAPI32.DLL!RegCreateKeyA", 3) /* LSTATUS RegCreateKeyA(HKEY hKey, LPCSTR lpSubKey, PHKEY phkResult) */
SIG("ADVAPI32.DLL!RegCreateKeyExA", 9) /* LSTATUS RegCreateKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD Reserved, LPSTR lpClass, DWORD dwOptions, REGSAM samDesired, LPSECURITY_ATTRIBUTES lpSecurityAttributes, PHKEY phkResult, LPDWORD lpdwDisposition) */
SIG("ADVAPI32.DLL!RegDeleteValueA", 2) /* LSTATUS RegDeleteValueA(HKEY hKey, LPCSTR lpValueName) */
SIG("ADVAPI32.DLL!RegEnumValueA", 8) /* LSTATUS RegEnumValueA(HKEY hKey, DWORD dwIndex, LPSTR lpValueName, LPDWORD lpcchValueName, LPDWORD lpReserved, LPDWORD lpType, LPBYTE lpData, LPDWORD lpcbData) */
SIG("ADVAPI32.DLL!RegOpenKeyA", 3) /* LSTATUS RegOpenKeyA(HKEY hKey, LPCSTR lpSubKey, PHKEY phkResult) */
SIG("ADVAPI32.DLL!RegOpenKeyExA", 5) /* LSTATUS RegOpenKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD ulOptions, REGSAM samDesired, PHKEY phkResult) */
SIG("ADVAPI32.DLL!RegQueryValueExA", 6) /* LSTATUS RegQueryValueExA(HKEY hKey, LPCSTR lpValueName, LPDWORD lpReserved, LPDWORD lpType, LPBYTE lpData, LPDWORD lpcbData) */
SIG("ADVAPI32.DLL!RegSetValueExA", 6) /* LSTATUS RegSetValueExA(HKEY hKey, LPCSTR lpValueName, DWORD Reserved, DWORD dwType, BYTE * lpData, DWORD cbData) */
SIG("ADVAPI32.DLL!SetSecurityDescriptorDacl", 4) /* BOOL SetSecurityDescriptorDacl(PSECURITY_DESCRIPTOR pSecurityDescriptor, BOOL bDaclPresent, PACL pDacl, BOOL bDaclDefaulted) */
SIG("D3D8.DLL!Direct3DCreate8", 1) /* undefined Direct3DCreate8(void) */
SIG("DINPUT8.DLL!DirectInput8Create", 5) /* undefined DirectInput8Create(void) */
SIG("DSOUND.DLL!DirectSoundCreate", 3) /* undefined DirectSoundCreate(void) */
SIG("GDI32.DLL!CreateCompatibleDC", 1) /* HDC CreateCompatibleDC(HDC hdc) */
SIG("GDI32.DLL!CreateDIBSection", 6) /* HBITMAP CreateDIBSection(HDC hdc, BITMAPINFO * lpbmi, UINT usage, void * * ppvBits, HANDLE hSection, DWORD offset) */
SIG("GDI32.DLL!CreateFontA", 14) /* HFONT CreateFontA(int cHeight, int cWidth, int cEscapement, int cOrientation, int cWeight, DWORD bItalic, DWORD bUnderline, DWORD bStrikeOut, DWORD iCharSet, DWORD iOutPrecision, DWORD iClipPrecision, DWORD iQuality, DWORD iPitchAndFamily, LPCSTR pszFaceName) */
SIG("GDI32.DLL!DeleteDC", 1) /* BOOL DeleteDC(HDC hdc) */
SIG("GDI32.DLL!DeleteObject", 1) /* BOOL DeleteObject(HGDIOBJ ho) */
SIG("GDI32.DLL!ExtTextOutW", 8) /* BOOL ExtTextOutW(HDC hdc, int x, int y, UINT options, RECT * lprect, LPCWSTR lpString, UINT c, INT * lpDx) */
SIG("GDI32.DLL!GetStockObject", 1) /* HGDIOBJ GetStockObject(int i) */
SIG("GDI32.DLL!GetTextExtentPoint32A", 4) /* BOOL GetTextExtentPoint32A(HDC hdc, LPCSTR lpString, int c, LPSIZE psizl) */
SIG("GDI32.DLL!SelectObject", 2) /* HGDIOBJ SelectObject(HDC hdc, HGDIOBJ h) */
SIG("GDI32.DLL!SetBkColor", 2) /* COLORREF SetBkColor(HDC hdc, COLORREF color) */
SIG("GDI32.DLL!SetMapMode", 2) /* int SetMapMode(HDC hdc, int iMode) */
SIG("GDI32.DLL!SetTextAlign", 2) /* UINT SetTextAlign(HDC hdc, UINT align) */
SIG("GDI32.DLL!SetTextColor", 2) /* COLORREF SetTextColor(HDC hdc, COLORREF color) */
SIG("IMM32.DLL!ImmAssociateContext", 2) /* HIMC ImmAssociateContext(HWND param_1, HIMC param_2) */
SIG("IMM32.DLL!ImmDisableIME", 1) /* BOOL ImmDisableIME(DWORD param_1) */
SIG("IMM32.DLL!ImmGetCandidateListW", 4) /* DWORD ImmGetCandidateListW(HIMC param_1, DWORD deIndex, LPCANDIDATELIST lpCandList, DWORD dwBufLen) */
SIG("IMM32.DLL!ImmGetCompositionStringW", 4) /* LONG ImmGetCompositionStringW(HIMC param_1, DWORD param_2, LPVOID lpBuf, DWORD dwBufLen) */
SIG("IMM32.DLL!ImmGetContext", 1) /* HIMC ImmGetContext(HWND param_1) */
SIG("IMM32.DLL!ImmGetConversionStatus", 3) /* BOOL ImmGetConversionStatus(HIMC param_1, LPDWORD lpfdwConversion, LPDWORD lpfdwSentence) */
SIG("IMM32.DLL!ImmGetDefaultIMEWnd", 1) /* HWND ImmGetDefaultIMEWnd(HWND param_1) */
SIG("IMM32.DLL!ImmGetDescriptionW", 3) /* UINT ImmGetDescriptionW(HKL param_1, LPWSTR lpszDescription, UINT uBufLen) */
SIG("IMM32.DLL!ImmGetOpenStatus", 1) /* BOOL ImmGetOpenStatus(HIMC param_1) */
SIG("IMM32.DLL!ImmIsIME", 1) /* BOOL ImmIsIME(HKL param_1) */
SIG("IMM32.DLL!ImmNotifyIME", 4) /* BOOL ImmNotifyIME(HIMC param_1, DWORD dwAction, DWORD dwIndex, DWORD dwValue) */
SIG("IMM32.DLL!ImmReleaseContext", 2) /* BOOL ImmReleaseContext(HWND param_1, HIMC param_2) */
SIG("IMM32.DLL!ImmSetCandidateWindow", 2) /* BOOL ImmSetCandidateWindow(HIMC param_1, LPCANDIDATEFORM lpCandidate) */
SIG("IMM32.DLL!ImmSetCompositionWindow", 2) /* BOOL ImmSetCompositionWindow(HIMC param_1, LPCOMPOSITIONFORM lpCompForm) */
SIG("IMM32.DLL!ImmSetConversionStatus", 3) /* BOOL ImmSetConversionStatus(HIMC param_1, DWORD param_2, DWORD param_3) */
SIG("IMM32.DLL!ImmSetOpenStatus", 2) /* BOOL ImmSetOpenStatus(HIMC param_1, BOOL param_2) */
SIG("KERNEL32.DLL!CloseHandle", 1) /* BOOL CloseHandle(HANDLE hObject) */
SIG("KERNEL32.DLL!CompareStringA", 6) /* int CompareStringA(LCID Locale, DWORD dwCmpFlags, PCNZCH lpString1, int cchCount1, PCNZCH lpString2, int cchCount2) */
SIG("KERNEL32.DLL!CompareStringW", 6) /* int CompareStringW(LCID Locale, DWORD dwCmpFlags, PCNZWCH lpString1, int cchCount1, PCNZWCH lpString2, int cchCount2) */
SIG("KERNEL32.DLL!CopyFileA", 3) /* BOOL CopyFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName, BOOL bFailIfExists) */
SIG("KERNEL32.DLL!CreateDirectoryA", 2) /* BOOL CreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes) */
SIG("KERNEL32.DLL!CreateEventA", 4) /* HANDLE CreateEventA(LPSECURITY_ATTRIBUTES lpEventAttributes, BOOL bManualReset, BOOL bInitialState, LPCSTR lpName) */
SIG("KERNEL32.DLL!CreateFileA", 7) /* HANDLE CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) */
SIG("KERNEL32.DLL!CreateFileMappingA", 6) /* HANDLE CreateFileMappingA(HANDLE hFile, LPSECURITY_ATTRIBUTES lpFileMappingAttributes, DWORD flProtect, DWORD dwMaximumSizeHigh, DWORD dwMaximumSizeLow, LPCSTR lpName) */
SIG("KERNEL32.DLL!CreateFileW", 7) /* HANDLE CreateFileW(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) */
SIG("KERNEL32.DLL!CreateMutexA", 3) /* HANDLE CreateMutexA(LPSECURITY_ATTRIBUTES lpMutexAttributes, BOOL bInitialOwner, LPCSTR lpName) */
SIG("KERNEL32.DLL!CreatePipe", 4) /* BOOL CreatePipe(PHANDLE hReadPipe, PHANDLE hWritePipe, LPSECURITY_ATTRIBUTES lpPipeAttributes, DWORD nSize) */
SIG("KERNEL32.DLL!CreateProcessA", 10) /* BOOL CreateProcessA(LPCSTR lpApplicationName, LPSTR lpCommandLine, LPSECURITY_ATTRIBUTES lpProcessAttributes, LPSECURITY_ATTRIBUTES lpThreadAttributes, BOOL bInheritHandles, DWORD dwCreationFlags, LPVOID lpEnvironment, LPCSTR lpCurrentDirectory, LPSTARTUPINFOA lpStartupInfo, LPPROCESS_INFORMATION lpProcessInformation) */
SIG("KERNEL32.DLL!CreateThread", 6) /* HANDLE CreateThread(LPSECURITY_ATTRIBUTES lpThreadAttributes, SIZE_T dwStackSize, LPTHREAD_START_ROUTINE lpStartAddress, LPVOID lpParameter, DWORD dwCreationFlags, LPDWORD lpThreadId) */
SIG("KERNEL32.DLL!DeleteCriticalSection", 1) /* void DeleteCriticalSection(LPCRITICAL_SECTION lpCriticalSection) */
SIG("KERNEL32.DLL!DeleteFileA", 1) /* BOOL DeleteFileA(LPCSTR lpFileName) */
SIG("KERNEL32.DLL!DuplicateHandle", 7) /* BOOL DuplicateHandle(HANDLE hSourceProcessHandle, HANDLE hSourceHandle, HANDLE hTargetProcessHandle, LPHANDLE lpTargetHandle, DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwOptions) */
SIG("KERNEL32.DLL!EnterCriticalSection", 1) /* void EnterCriticalSection(LPCRITICAL_SECTION lpCriticalSection) */
SIG("KERNEL32.DLL!EnumSystemLocalesA", 2) /* BOOL EnumSystemLocalesA(LOCALE_ENUMPROCA lpLocaleEnumProc, DWORD dwFlags) */
SIG("KERNEL32.DLL!ExitProcess", 1) /* void ExitProcess(UINT uExitCode) */
SIG("KERNEL32.DLL!ExitThread", 1) /* void ExitThread(DWORD dwExitCode) */
SIG("KERNEL32.DLL!FileTimeToLocalFileTime", 2) /* BOOL FileTimeToLocalFileTime(FILETIME * lpFileTime, LPFILETIME lpLocalFileTime) */
SIG("KERNEL32.DLL!FileTimeToSystemTime", 2) /* BOOL FileTimeToSystemTime(FILETIME * lpFileTime, LPSYSTEMTIME lpSystemTime) */
SIG("KERNEL32.DLL!FindClose", 1) /* BOOL FindClose(HANDLE hFindFile) */
SIG("KERNEL32.DLL!FindFirstFileA", 2) /* HANDLE FindFirstFileA(LPCSTR lpFileName, LPWIN32_FIND_DATAA lpFindFileData) */
SIG("KERNEL32.DLL!FindNextFileA", 2) /* BOOL FindNextFileA(HANDLE hFindFile, LPWIN32_FIND_DATAA lpFindFileData) */
SIG("KERNEL32.DLL!FlushFileBuffers", 1) /* BOOL FlushFileBuffers(HANDLE hFile) */
SIG("KERNEL32.DLL!FreeEnvironmentStringsA", 1) /* BOOL FreeEnvironmentStringsA(LPCH param_1) */
SIG("KERNEL32.DLL!FreeEnvironmentStringsW", 1) /* BOOL FreeEnvironmentStringsW(LPWCH param_1) */
SIG("KERNEL32.DLL!FreeLibrary", 1) /* BOOL FreeLibrary(HMODULE hLibModule) */
SIG("KERNEL32.DLL!GetACP", 0) /* UINT GetACP(void) */
SIG("KERNEL32.DLL!GetCPInfo", 2) /* BOOL GetCPInfo(UINT CodePage, LPCPINFO lpCPInfo) */
SIG("KERNEL32.DLL!GetCommandLineA", 0) /* LPSTR GetCommandLineA(void) */
SIG("KERNEL32.DLL!GetComputerNameA", 2) /* BOOL GetComputerNameA(LPSTR lpBuffer, LPDWORD nSize) */
SIG("KERNEL32.DLL!GetCurrentDirectoryA", 2) /* DWORD GetCurrentDirectoryA(DWORD nBufferLength, LPSTR lpBuffer) */
SIG("KERNEL32.DLL!GetCurrentProcess", 0) /* HANDLE GetCurrentProcess(void) */
SIG("KERNEL32.DLL!GetCurrentProcessId", 0) /* DWORD GetCurrentProcessId(void) */
SIG("KERNEL32.DLL!GetCurrentThreadId", 0) /* DWORD GetCurrentThreadId(void) */
SIG("KERNEL32.DLL!GetDateFormatA", 6) /* int GetDateFormatA(LCID Locale, DWORD dwFlags, SYSTEMTIME * lpDate, LPCSTR lpFormat, LPSTR lpDateStr, int cchDate) */
SIG("KERNEL32.DLL!GetDriveTypeA", 1) /* UINT GetDriveTypeA(LPCSTR lpRootPathName) */
SIG("KERNEL32.DLL!GetEnvironmentStrings", 0) /* LPCH GetEnvironmentStrings(void) */
SIG("KERNEL32.DLL!GetEnvironmentStringsW", 0) /* LPWCH GetEnvironmentStringsW(void) */
SIG("KERNEL32.DLL!GetExitCodeProcess", 2) /* BOOL GetExitCodeProcess(HANDLE hProcess, LPDWORD lpExitCode) */
SIG("KERNEL32.DLL!GetFileAttributesA", 1) /* DWORD GetFileAttributesA(LPCSTR lpFileName) */
SIG("KERNEL32.DLL!GetFileSize", 2) /* DWORD GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh) */
SIG("KERNEL32.DLL!GetFileType", 1) /* DWORD GetFileType(HANDLE hFile) */
SIG("KERNEL32.DLL!GetFullPathNameA", 4) /* DWORD GetFullPathNameA(LPCSTR lpFileName, DWORD nBufferLength, LPSTR lpBuffer, LPSTR * lpFilePart) */
SIG("KERNEL32.DLL!GetLastError", 0) /* DWORD GetLastError(void) */
SIG("KERNEL32.DLL!GetLocalTime", 1) /* void GetLocalTime(LPSYSTEMTIME lpSystemTime) */
SIG("KERNEL32.DLL!GetLocaleInfoA", 4) /* int GetLocaleInfoA(LCID Locale, LCTYPE LCType, LPSTR lpLCData, int cchData) */
SIG("KERNEL32.DLL!GetLocaleInfoW", 4) /* int GetLocaleInfoW(LCID Locale, LCTYPE LCType, LPWSTR lpLCData, int cchData) */
SIG("KERNEL32.DLL!GetModuleFileNameA", 3) /* DWORD GetModuleFileNameA(HMODULE hModule, LPSTR lpFilename, DWORD nSize) */
SIG("KERNEL32.DLL!GetModuleFileNameW", 3) /* DWORD GetModuleFileNameW(HMODULE hModule, LPWSTR lpFilename, DWORD nSize) */
SIG("KERNEL32.DLL!GetModuleHandleA", 1) /* HMODULE GetModuleHandleA(LPCSTR lpModuleName) */
SIG("KERNEL32.DLL!GetOEMCP", 0) /* UINT GetOEMCP(void) */
SIG("KERNEL32.DLL!GetProcAddress", 2) /* FARPROC GetProcAddress(HMODULE hModule, LPCSTR lpProcName) */
SIG("KERNEL32.DLL!GetProcessHeap", 0) /* HANDLE GetProcessHeap(void) */
SIG("KERNEL32.DLL!GetStartupInfoA", 1) /* void GetStartupInfoA(LPSTARTUPINFOA lpStartupInfo) */
SIG("KERNEL32.DLL!GetStdHandle", 1) /* HANDLE GetStdHandle(DWORD nStdHandle) */
SIG("KERNEL32.DLL!GetStringTypeA", 5) /* BOOL GetStringTypeA(LCID Locale, DWORD dwInfoType, LPCSTR lpSrcStr, int cchSrc, LPWORD lpCharType) */
SIG("KERNEL32.DLL!GetStringTypeW", 4) /* BOOL GetStringTypeW(DWORD dwInfoType, LPCWSTR lpSrcStr, int cchSrc, LPWORD lpCharType) */
SIG("KERNEL32.DLL!GetSystemDirectoryA", 2) /* UINT GetSystemDirectoryA(LPSTR lpBuffer, UINT uSize) */
SIG("KERNEL32.DLL!GetSystemInfo", 1) /* void GetSystemInfo(LPSYSTEM_INFO lpSystemInfo) */
SIG("KERNEL32.DLL!GetSystemTimeAsFileTime", 1) /* void GetSystemTimeAsFileTime(LPFILETIME lpSystemTimeAsFileTime) */
SIG("KERNEL32.DLL!GetTempFileNameA", 4) /* UINT GetTempFileNameA(LPCSTR lpPathName, LPCSTR lpPrefixString, UINT uUnique, LPSTR lpTempFileName) */
SIG("KERNEL32.DLL!GetTempPathA", 2) /* DWORD GetTempPathA(DWORD nBufferLength, LPSTR lpBuffer) */
SIG("KERNEL32.DLL!GetTickCount", 0) /* DWORD GetTickCount(void) */
SIG("KERNEL32.DLL!GetTimeFormatA", 6) /* int GetTimeFormatA(LCID Locale, DWORD dwFlags, SYSTEMTIME * lpTime, LPCSTR lpFormat, LPSTR lpTimeStr, int cchTime) */
SIG("KERNEL32.DLL!GetTimeZoneInformation", 1) /* DWORD GetTimeZoneInformation(LPTIME_ZONE_INFORMATION lpTimeZoneInformation) */
SIG("KERNEL32.DLL!GetUserDefaultLCID", 0) /* LCID GetUserDefaultLCID(void) */
SIG("KERNEL32.DLL!GetVersionExA", 1) /* BOOL GetVersionExA(LPOSVERSIONINFOA lpVersionInformation) */
SIG("KERNEL32.DLL!HeapAlloc", 3) /* LPVOID HeapAlloc(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes) */
SIG("KERNEL32.DLL!HeapCreate", 3) /* HANDLE HeapCreate(DWORD flOptions, SIZE_T dwInitialSize, SIZE_T dwMaximumSize) */
SIG("KERNEL32.DLL!HeapDestroy", 1) /* BOOL HeapDestroy(HANDLE hHeap) */
SIG("KERNEL32.DLL!HeapFree", 3) /* BOOL HeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem) */
SIG("KERNEL32.DLL!HeapReAlloc", 4) /* LPVOID HeapReAlloc(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, SIZE_T dwBytes) */
SIG("KERNEL32.DLL!HeapSize", 3) /* SIZE_T HeapSize(HANDLE hHeap, DWORD dwFlags, LPCVOID lpMem) */
SIG("KERNEL32.DLL!InitializeCriticalSection", 1) /* void InitializeCriticalSection(LPCRITICAL_SECTION lpCriticalSection) */
SIG("KERNEL32.DLL!InterlockedDecrement", 1) /* LONG InterlockedDecrement(LONG * lpAddend) */
SIG("KERNEL32.DLL!InterlockedExchange", 2) /* LONG InterlockedExchange(LONG * Target, LONG Value) */
SIG("KERNEL32.DLL!InterlockedIncrement", 1) /* LONG InterlockedIncrement(LONG * lpAddend) */
SIG("KERNEL32.DLL!IsBadCodePtr", 1) /* BOOL IsBadCodePtr(FARPROC lpfn) */
SIG("KERNEL32.DLL!IsBadReadPtr", 2) /* BOOL IsBadReadPtr(void * lp, UINT_PTR ucb) */
SIG("KERNEL32.DLL!IsBadWritePtr", 2) /* BOOL IsBadWritePtr(LPVOID lp, UINT_PTR ucb) */
SIG("KERNEL32.DLL!IsProcessorFeaturePresent", 1) /* BOOL IsProcessorFeaturePresent(DWORD ProcessorFeature) */
SIG("KERNEL32.DLL!IsValidCodePage", 1) /* BOOL IsValidCodePage(UINT CodePage) */
SIG("KERNEL32.DLL!IsValidLocale", 2) /* BOOL IsValidLocale(LCID Locale, DWORD dwFlags) */
SIG("KERNEL32.DLL!LCMapStringA", 6) /* int LCMapStringA(LCID Locale, DWORD dwMapFlags, LPCSTR lpSrcStr, int cchSrc, LPSTR lpDestStr, int cchDest) */
SIG("KERNEL32.DLL!LCMapStringW", 6) /* int LCMapStringW(LCID Locale, DWORD dwMapFlags, LPCWSTR lpSrcStr, int cchSrc, LPWSTR lpDestStr, int cchDest) */
SIG("KERNEL32.DLL!LeaveCriticalSection", 1) /* void LeaveCriticalSection(LPCRITICAL_SECTION lpCriticalSection) */
SIG("KERNEL32.DLL!LoadLibraryA", 1) /* HMODULE LoadLibraryA(LPCSTR lpLibFileName) */
SIG("KERNEL32.DLL!LoadLibraryExA", 3) /* HMODULE LoadLibraryExA(LPCSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) */
SIG("KERNEL32.DLL!MapViewOfFile", 5) /* LPVOID MapViewOfFile(HANDLE hFileMappingObject, DWORD dwDesiredAccess, DWORD dwFileOffsetHigh, DWORD dwFileOffsetLow, SIZE_T dwNumberOfBytesToMap) */
SIG("KERNEL32.DLL!MoveFileA", 2) /* BOOL MoveFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName) */
SIG("KERNEL32.DLL!MoveFileExA", 3) /* BOOL MoveFileExA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName, DWORD dwFlags) */
SIG("KERNEL32.DLL!MultiByteToWideChar", 6) /* int MultiByteToWideChar(UINT CodePage, DWORD dwFlags, LPCSTR lpMultiByteStr, int cbMultiByte, LPWSTR lpWideCharStr, int cchWideChar) */
SIG("KERNEL32.DLL!OpenEventA", 3) /* HANDLE OpenEventA(DWORD dwDesiredAccess, BOOL bInheritHandle, LPCSTR lpName) */
SIG("KERNEL32.DLL!OpenFileMappingA", 3) /* HANDLE OpenFileMappingA(DWORD dwDesiredAccess, BOOL bInheritHandle, LPCSTR lpName) */
SIG("KERNEL32.DLL!OpenMutexA", 3) /* HANDLE OpenMutexA(DWORD dwDesiredAccess, BOOL bInheritHandle, LPCSTR lpName) */
SIG("KERNEL32.DLL!OutputDebugStringA", 1) /* void OutputDebugStringA(LPCSTR lpOutputString) */
SIG("KERNEL32.DLL!PeekNamedPipe", 6) /* BOOL PeekNamedPipe(HANDLE hNamedPipe, LPVOID lpBuffer, DWORD nBufferSize, LPDWORD lpBytesRead, LPDWORD lpTotalBytesAvail, LPDWORD lpBytesLeftThisMessage) */
SIG("KERNEL32.DLL!QueryPerformanceCounter", 1) /* BOOL QueryPerformanceCounter(LARGE_INTEGER * lpPerformanceCount) */
SIG("KERNEL32.DLL!QueryPerformanceFrequency", 1) /* BOOL QueryPerformanceFrequency(LARGE_INTEGER * lpFrequency) */
SIG("KERNEL32.DLL!ReadFile", 5) /* BOOL ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead, LPDWORD lpNumberOfBytesRead, LPOVERLAPPED lpOverlapped) */
SIG("KERNEL32.DLL!ReleaseMutex", 1) /* BOOL ReleaseMutex(HANDLE hMutex) */
SIG("KERNEL32.DLL!ResetEvent", 1) /* BOOL ResetEvent(HANDLE hEvent) */
SIG("KERNEL32.DLL!ResumeThread", 1) /* DWORD ResumeThread(HANDLE hThread) */
SIG("KERNEL32.DLL!RtlUnwind", 4) /* void RtlUnwind(PVOID TargetFrame, PVOID TargetIp, PEXCEPTION_RECORD ExceptionRecord, PVOID ReturnValue) */
SIG("KERNEL32.DLL!SetCurrentDirectoryA", 1) /* BOOL SetCurrentDirectoryA(LPCSTR lpPathName) */
SIG("KERNEL32.DLL!SetEndOfFile", 1) /* BOOL SetEndOfFile(HANDLE hFile) */
SIG("KERNEL32.DLL!SetEnvironmentVariableA", 2) /* BOOL SetEnvironmentVariableA(LPCSTR lpName, LPCSTR lpValue) */
SIG("KERNEL32.DLL!SetEvent", 1) /* BOOL SetEvent(HANDLE hEvent) */
SIG("KERNEL32.DLL!SetFileAttributesA", 2) /* BOOL SetFileAttributesA(LPCSTR lpFileName, DWORD dwFileAttributes) */
SIG("KERNEL32.DLL!SetFilePointer", 4) /* DWORD SetFilePointer(HANDLE hFile, LONG lDistanceToMove, PLONG lpDistanceToMoveHigh, DWORD dwMoveMethod) */
SIG("KERNEL32.DLL!SetHandleCount", 1) /* UINT SetHandleCount(UINT uNumber) */
SIG("KERNEL32.DLL!SetLastError", 1) /* void SetLastError(DWORD dwErrCode) */
SIG("KERNEL32.DLL!SetStdHandle", 2) /* BOOL SetStdHandle(DWORD nStdHandle, HANDLE hHandle) */
SIG("KERNEL32.DLL!SetThreadPriority", 2) /* BOOL SetThreadPriority(HANDLE hThread, int nPriority) */
SIG("KERNEL32.DLL!SetUnhandledExceptionFilter", 1) /* LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER lpTopLevelExceptionFilter) */
SIG("KERNEL32.DLL!Sleep", 1) /* void Sleep(DWORD dwMilliseconds) */
SIG("KERNEL32.DLL!SleepEx", 2) /* DWORD SleepEx(DWORD dwMilliseconds, BOOL bAlertable) */
SIG("KERNEL32.DLL!TerminateProcess", 2) /* BOOL TerminateProcess(HANDLE hProcess, UINT uExitCode) */
SIG("KERNEL32.DLL!TerminateThread", 2) /* BOOL TerminateThread(HANDLE hThread, DWORD dwExitCode) */
SIG("KERNEL32.DLL!TlsAlloc", 0) /* DWORD TlsAlloc(void) */
SIG("KERNEL32.DLL!TlsFree", 1) /* BOOL TlsFree(DWORD dwTlsIndex) */
SIG("KERNEL32.DLL!TlsGetValue", 1) /* LPVOID TlsGetValue(DWORD dwTlsIndex) */
SIG("KERNEL32.DLL!TlsSetValue", 2) /* BOOL TlsSetValue(DWORD dwTlsIndex, LPVOID lpTlsValue) */
SIG("KERNEL32.DLL!UnhandledExceptionFilter", 1) /* LONG UnhandledExceptionFilter(_EXCEPTION_POINTERS * ExceptionInfo) */
SIG("KERNEL32.DLL!UnmapViewOfFile", 1) /* BOOL UnmapViewOfFile(LPCVOID lpBaseAddress) */
SIG("KERNEL32.DLL!VirtualAlloc", 4) /* LPVOID VirtualAlloc(LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect) */
SIG("KERNEL32.DLL!VirtualFree", 3) /* BOOL VirtualFree(LPVOID lpAddress, SIZE_T dwSize, DWORD dwFreeType) */
SIG("KERNEL32.DLL!VirtualProtect", 4) /* BOOL VirtualProtect(LPVOID lpAddress, SIZE_T dwSize, DWORD flNewProtect, PDWORD lpflOldProtect) */
SIG("KERNEL32.DLL!VirtualQuery", 3) /* SIZE_T VirtualQuery(LPCVOID lpAddress, PMEMORY_BASIC_INFORMATION lpBuffer, SIZE_T dwLength) */
SIG("KERNEL32.DLL!WaitForMultipleObjects", 4) /* DWORD WaitForMultipleObjects(DWORD nCount, HANDLE * lpHandles, BOOL bWaitAll, DWORD dwMilliseconds) */
SIG("KERNEL32.DLL!WaitForSingleObject", 2) /* DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds) */
SIG("KERNEL32.DLL!WideCharToMultiByte", 8) /* int WideCharToMultiByte(UINT CodePage, DWORD dwFlags, LPCWSTR lpWideCharStr, int cchWideChar, LPSTR lpMultiByteStr, int cbMultiByte, LPCSTR lpDefaultChar, LPBOOL lpUsedDefaultChar) */
SIG("KERNEL32.DLL!WriteFile", 5) /* BOOL WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite, LPDWORD lpNumberOfBytesWritten, LPOVERLAPPED lpOverlapped) */
SIG("KERNEL32.DLL!lstrcatA", 2) /* LPSTR lstrcatA(LPSTR lpString1, LPCSTR lpString2) */
SIG("KERNEL32.DLL!lstrcmpA", 2) /* int lstrcmpA(LPCSTR lpString1, LPCSTR lpString2) */
SIG("KERNEL32.DLL!lstrcpyA", 2) /* LPSTR lstrcpyA(LPSTR lpString1, LPCSTR lpString2) */
SIG("KERNEL32.DLL!lstrlenA", 1) /* int lstrlenA(LPCSTR lpString) */
SIG("SHELL32.DLL!ShellExecuteA", 6) /* HINSTANCE ShellExecuteA(HWND hwnd, LPCSTR lpOperation, LPCSTR lpFile, LPCSTR lpParameters, LPCSTR lpDirectory, INT nShowCmd) */
SIG("SNMPAPI.DLL!SnmpUtilOidCpy", 2) /* INT SnmpUtilOidCpy(AsnObjectIdentifier * pOidDst, AsnObjectIdentifier * pOidSrc) */
SIG("SNMPAPI.DLL!SnmpUtilOidNCmp", 3) /* INT SnmpUtilOidNCmp(AsnObjectIdentifier * pOid1, AsnObjectIdentifier * pOid2, UINT nSubIds) */
SIG("SNMPAPI.DLL!SnmpUtilVarBindFree", 1) /* void SnmpUtilVarBindFree(SnmpVarBind * pVb) */
SIG("USER32.DLL!AttachThreadInput", 3) /* BOOL AttachThreadInput(DWORD idAttach, DWORD idAttachTo, BOOL fAttach) */
SIG("USER32.DLL!CallWindowProcA", 5) /* LRESULT CallWindowProcA(WNDPROC lpPrevWndFunc, HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) */
SIG("USER32.DLL!ClientToScreen", 2) /* BOOL ClientToScreen(HWND hWnd, LPPOINT lpPoint) */
SIG("USER32.DLL!CreateWindowExA", 12) /* HWND CreateWindowExA(DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName, DWORD dwStyle, int X, int Y, int nWidth, int nHeight, HWND hWndParent, HMENU hMenu, HINSTANCE hInstance, LPVOID lpParam) */
SIG("USER32.DLL!DefWindowProcA", 4) /* LRESULT DefWindowProcA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) */
SIG("USER32.DLL!DispatchMessageA", 1) /* LRESULT DispatchMessageA(MSG * lpMsg) */
SIG("USER32.DLL!GetClientRect", 2) /* BOOL GetClientRect(HWND hWnd, LPRECT lpRect) */
SIG("USER32.DLL!GetCursorPos", 1) /* BOOL GetCursorPos(LPPOINT lpPoint) */
SIG("USER32.DLL!GetKeyboardLayout", 1) /* HKL GetKeyboardLayout(DWORD idThread) */
SIG("USER32.DLL!GetSystemMetrics", 1) /* int GetSystemMetrics(int nIndex) */
SIG("USER32.DLL!GetWindow", 2) /* HWND GetWindow(HWND hWnd, UINT uCmd) */
SIG("USER32.DLL!GetWindowLongA", 2) /* LONG GetWindowLongA(HWND hWnd, int nIndex) */
SIG("USER32.DLL!GetWindowRect", 2) /* BOOL GetWindowRect(HWND hWnd, LPRECT lpRect) */
SIG("USER32.DLL!GetWindowThreadProcessId", 2) /* DWORD GetWindowThreadProcessId(HWND hWnd, LPDWORD lpdwProcessId) */
SIG("USER32.DLL!IntersectRect", 3) /* BOOL IntersectRect(LPRECT lprcDst, RECT * lprcSrc1, RECT * lprcSrc2) */
SIG("USER32.DLL!LoadCursorA", 2) /* HCURSOR LoadCursorA(HINSTANCE hInstance, LPCSTR lpCursorName) */
SIG("USER32.DLL!LoadIconA", 2) /* HICON LoadIconA(HINSTANCE hInstance, LPCSTR lpIconName) */
SIG("USER32.DLL!MessageBoxA", 4) /* int MessageBoxA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType) */
SIG("USER32.DLL!MessageBoxW", 4) /* int MessageBoxW(HWND hWnd, LPCWSTR lpText, LPCWSTR lpCaption, UINT uType) */
SIG("USER32.DLL!MoveWindow", 6) /* BOOL MoveWindow(HWND hWnd, int X, int Y, int nWidth, int nHeight, BOOL bRepaint) */
SIG("USER32.DLL!OffsetRect", 3) /* BOOL OffsetRect(LPRECT lprc, int dx, int dy) */
SIG("USER32.DLL!PeekMessageA", 5) /* BOOL PeekMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg) */
SIG("USER32.DLL!RegisterClassA", 1) /* ATOM RegisterClassA(WNDCLASSA * lpWndClass) */
SIG("USER32.DLL!ScreenToClient", 2) /* BOOL ScreenToClient(HWND hWnd, LPPOINT lpPoint) */
SIG("USER32.DLL!SendMessageA", 4) /* LRESULT SendMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) */
SIG("USER32.DLL!SetActiveWindow", 1) /* HWND SetActiveWindow(HWND hWnd) */
SIG("USER32.DLL!SetCursor", 1) /* HCURSOR SetCursor(HCURSOR hCursor) */
SIG("USER32.DLL!SetCursorPos", 2) /* BOOL SetCursorPos(int X, int Y) */
SIG("USER32.DLL!SetWindowLongA", 3) /* LONG SetWindowLongA(HWND hWnd, int nIndex, LONG dwNewLong) */
SIG("USER32.DLL!ShowCursor", 1) /* int ShowCursor(BOOL bShow) */
SIG("USER32.DLL!ShowWindow", 2) /* BOOL ShowWindow(HWND hWnd, int nCmdShow) */
SIG("USER32.DLL!TranslateMessage", 1) /* BOOL TranslateMessage(MSG * lpMsg) */
SIG("USER32.DLL!UpdateWindow", 1) /* BOOL UpdateWindow(HWND hWnd) */
SIG("USER32.DLL!wsprintfA", -1) /* int wsprintfA(LPSTR param_1, LPCSTR param_2, ...) */
SIG("WINMM.DLL!timeBeginPeriod", 1) /* MMRESULT timeBeginPeriod(UINT uPeriod) */
SIG("WINMM.DLL!timeEndPeriod", 1) /* MMRESULT timeEndPeriod(UINT uPeriod) */
SIG("WINMM.DLL!timeGetTime", 0) /* DWORD timeGetTime(void) */
SIG("WS2_32.DLL!WSASend", 7) /* undefined WSASend(void) */
SIG("WSOCK32.DLL!WSACleanup", 0) /* int WSACleanup(void) */
SIG("WSOCK32.DLL!WSAGetLastError", 0) /* int WSAGetLastError(void) */
SIG("WSOCK32.DLL!WSAStartup", 2) /* int WSAStartup(WORD wVersionRequired, LPWSADATA lpWSAData) */
SIG("WSOCK32.DLL!__WSAFDIsSet", 2) /* int __WSAFDIsSet(SOCKET param_1, fd_set * param_2) */
SIG("WSOCK32.DLL!closesocket", 1) /* int closesocket(SOCKET s) */
SIG("WSOCK32.DLL!connect", 3) /* int connect(SOCKET s, sockaddr * name, int namelen) */
SIG("WSOCK32.DLL!gethostbyaddr", 3) /* hostent * gethostbyaddr(char * addr, int len, int type) */
SIG("WSOCK32.DLL!gethostbyname", 1) /* hostent * gethostbyname(char * name) */
SIG("WSOCK32.DLL!getsockopt", 5) /* int getsockopt(SOCKET s, int level, int optname, char * optval, int * optlen) */
SIG("WSOCK32.DLL!htons", 1) /* u_short htons(u_short hostshort) */
SIG("WSOCK32.DLL!inet_addr", 1) /* ulong inet_addr(char * cp) */
SIG("WSOCK32.DLL!recv", 4) /* int recv(SOCKET s, char * buf, int len, int flags) */
SIG("WSOCK32.DLL!recvfrom", 6) /* int recvfrom(SOCKET s, char * buf, int len, int flags, sockaddr * from, int * fromlen) */
SIG("WSOCK32.DLL!select", 5) /* int select(int nfds, fd_set * readfds, fd_set * writefds, fd_set * exceptfds, timeval * timeout) */
SIG("WSOCK32.DLL!send", 4) /* int send(SOCKET s, char * buf, int len, int flags) */
SIG("WSOCK32.DLL!sendto", 6) /* int sendto(SOCKET s, char * buf, int len, int flags, sockaddr * to, int tolen) */
SIG("WSOCK32.DLL!setsockopt", 5) /* int setsockopt(SOCKET s, int level, int optname, char * optval, int optlen) */
SIG("WSOCK32.DLL!shutdown", 2) /* int shutdown(SOCKET s, int how) */
SIG("WSOCK32.DLL!socket", 3) /* SOCKET socket(int af, int type, int protocol) */
