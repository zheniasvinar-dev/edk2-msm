// SPDX-License-Identifier: BSD-2-Clause-Patent
// ARM64 WinPE USB/storage inventory and read-only disk geometry/sector probe.
// This app writes only its log on volatile X:. No typed text is recorded.
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <cfgmgr32.h>
#include <cfg.h>
#include <winioctl.h>

static HANDLE output, logfile;
static WCHAR ids[65536];
static WCHAR property_ids[1024];
static DWORD key_count;
static BYTE first_sector[4096];
static PROCESS_INFORMATION wpe_process;
static CONFIGRET (WINAPI *list_size)(PULONG, PCWSTR, ULONG);
static CONFIGRET (WINAPI *list_ids)(PCWSTR, PWCHAR, ULONG, ULONG);
static CONFIGRET (WINAPI *locate)(PDEVINST, DEVINSTID_W, ULONG);
static CONFIGRET (WINAPI *node_status)(PULONG, PULONG, DEVINST, ULONG);
static CONFIGRET (WINAPI *node_property)(DEVINST, ULONG, PULONG, PVOID, PULONG, ULONG);

void *memset(void *p, int c, size_t n) {
  volatile unsigned char *b = p;
  while (n--) *b++ = (unsigned char)c;
  return p;
}
void *memcpy(void *p, const void *q, size_t n) {
  volatile unsigned char *b = p;
  const unsigned char *s = q;
  while (n--) *b++ = *s++;
  return p;
}
static void text(const char *s) {
  DWORD size = 0, wrote;
  while (s[size]) size++;
  WriteFile(output, s, size, &wrote, NULL);
  if (logfile != INVALID_HANDLE_VALUE) WriteFile(logfile, s, size, &wrote, NULL);
}
static void number(ULONGLONG n) {
  char b[24]; unsigned i = 23;
  b[i] = 0;
  do { b[--i] = (char)('0' + n % 10); n /= 10; } while (n);
  text(b + i);
}
static void wide(const WCHAR *s) {
  char b[128]; unsigned i = 0;
  while (*s) {
    b[i++] = *s < 128 ? (char)*s : '?'; s++;
    if (i == sizeof(b)-1) { b[i] = 0; text(b); i = 0; }
  }
  b[i] = 0; text(b);
}
static BOOL prefix(const WCHAR *s, const WCHAR *p) {
  while (*p) { if (*p++ != *s++) return FALSE; }
  return TRUE;
}
static void id_property(DEVINST dev, ULONG property, const char *label) {
  ULONG type = 0, size = sizeof(property_ids);
  CONFIGRET r = node_property(dev, property, &type, property_ids, &size, 0);
  text("    "); text(label); text("=");
  if (r != CR_SUCCESS || type != REG_MULTI_SZ || size > sizeof(property_ids)) {
    text("unavailable CM="); number(r); text("\r\n"); return;
  }
  // Configuration Manager returns a bounded MULTI_SZ, including both NULs.
  property_ids[1022] = property_ids[1023] = 0;
  for (unsigned i = 0; i < size/sizeof(WCHAR) && property_ids[i];) {
    unsigned next = i;
    while (next < size/sizeof(WCHAR) && property_ids[next]) next++;
    if (next == size/sizeof(WCHAR)) { text("[unterminated]"); break; }
    if (i) text(" | ");
    wide(property_ids+i); i = next+1;
  }
  text("\r\n");
}
static void status_line(const WCHAR *id, BOOL details) {
  DEVINST dev;
  ULONG flags = 0, problem = 0, type = 0, size;
  WCHAR service[80] = {0};
  CONFIGRET r = locate(&dev, (WCHAR *)id, CM_LOCATE_DEVNODE_NORMAL);
  text("  "); wide(id);
  if (r == CR_SUCCESS) r = node_status(&flags, &problem, dev, 0);
  if (r != CR_SUCCESS) { text(" CM error="); number(r); text("\r\n"); return; }
  text(" started="); number((flags & DN_STARTED) != 0);
  text(" problem="); number(problem);
  if (node_property) {
    size = sizeof(service);
    if (node_property(dev, CM_DRP_SERVICE, &type, service, &size, 0) == CR_SUCCESS) {
      service[79] = 0; text(" service="); wide(service);
    }
  }
  text("\r\n");
  if (details && node_property) {
    id_property(dev, CM_DRP_HARDWAREID, "Hardware IDs");
    id_property(dev, CM_DRP_COMPATIBLEIDS, "Compatible IDs");
  }
}
static void inventory(BOOL storage_only) {
  ULONG chars = 0, usb = 0, hid = 0, controllers = 0, storage = 0;
  CONFIGRET r = list_size(&chars, NULL, CM_GETIDLIST_FILTER_PRESENT);
  if (r != CR_SUCCESS || chars > sizeof(ids)/sizeof(ids[0])) {
    text("CM list size error="); number(r); text(" chars="); number(chars); text("\r\n"); return;
  }
  r = list_ids(NULL, ids, chars, CM_GETIDLIST_FILTER_PRESENT);
  if (r != CR_SUCCESS) { text("CM list error="); number(r); text("\r\n"); return; }
  for (WCHAR *id = ids; *id;) {
    BOOL u = prefix(id, L"USB\\"), h = prefix(id, L"HID\\");
    BOOL c = prefix(id, L"ACPI\\PNP0D10") || prefix(id, L"ACPI\\PNP0D15");
    BOOL s = prefix(id, L"ACPI\\PRP0001") || prefix(id, L"SCSI\\") || prefix(id, L"STORAGE\\");
    if ((!storage_only && (u || h || c)) || s) {
      status_line(id, storage_only); usb += u; hid += h; controllers += c; storage += s;
    }
    while (*id) id++;
    id++;
  }
  if (!storage_only) {
    text("[USB SUMMARY] xHCI ACPI="); number(controllers);
    text(" USB nodes="); number(usb); text(" HID nodes="); number(hid);
    text(" key presses="); number(key_count); text("\r\n");
  }
  text("[STORAGE SUMMARY] candidate/controller/SCSI/volume nodes="); number(storage); text("\r\n");
  if (wpe_process.hProcess) {
    DWORD code;
    if (GetExitCodeProcess(wpe_process.hProcess, &code)) {
      text("[WPEINIT] ");
      if (code == STILL_ACTIVE) text("running");
      else { text("exited code="); number(code); }
      text("\r\n");
    }
  }
}
static void disks(void) {
  WCHAR name[] = L"\\\\.\\PhysicalDrive0";
  union { DISK_GEOMETRY_EX geometry; BYTE buffer[512]; } info;
  DWORD returned, read;
  for (unsigned i = 0; i < 8; i++) {
    HANDLE disk;
    name[sizeof(name)/sizeof(name[0])-2] = (WCHAR)(L'0'+i);
    text("[DISK READ-ONLY] open PhysicalDrive"); number(i); text("\r\n");
    disk = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (disk == INVALID_HANDLE_VALUE) {
      text("  unavailable error="); number(GetLastError()); text("\r\n"); continue;
    }
    text("  geometry query\r\n");
    if (DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0,
                        &info, sizeof(info), &returned, NULL) &&
        returned >= FIELD_OFFSET(DISK_GEOMETRY_EX, Data)) {
      text("  bytes="); number((ULONGLONG)info.geometry.DiskSize.QuadPart);
      text(" sector="); number(info.geometry.Geometry.BytesPerSector); text("\r\n");
    } else { text("  geometry error="); number(GetLastError()); text("\r\n"); }
    text("  reading first 4096 bytes\r\n");
    if (ReadFile(disk, first_sector, sizeof(first_sector), &read, NULL) && read == sizeof(first_sector)) {
      text("  first-sector read PASS; boot signature=");
      number(first_sector[510] == 0x55 && first_sector[511] == 0xaa); text("\r\n");
    } else { text("  read failed error="); number(GetLastError()); text("\r\n"); }
    CloseHandle(disk);
  }
}
static void keys(void) {
  HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
  DWORD pending = 0, got = 0;
  INPUT_RECORD records[8];
  if (!GetNumberOfConsoleInputEvents(input, &pending) || pending == 0) return;
  if (!ReadConsoleInputW(input, records, pending > 8 ? 8 : pending, &got)) return;
  for (DWORD i = 0; i < got; i++)
    if (records[i].EventType == KEY_EVENT && records[i].Event.KeyEvent.bKeyDown) key_count++;
}
void mainCRTStartup(void) {
  SYSTEM_INFO system;
  MEMORYSTATUSEX memory = {0};
  HMODULE cm;
  STARTUPINFOW startup = {0};
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
  output = GetStdHandle(STD_OUTPUT_HANDLE);
  logfile = CreateFileW(L"X:\\laurel-usb-diag.log", FILE_APPEND_DATA,
    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  text("\r\n[LAUREL WINDOWS USB DIAGNOSTICS]\r\n");
  GetNativeSystemInfo(&system);
  text("ARM architecture="); number(system.wProcessorArchitecture);
  text(" processors="); number(system.dwNumberOfProcessors); text("\r\n");
  memory.dwLength = sizeof(memory);
  if (GlobalMemoryStatusEx(&memory)) {
    text("RAM MiB total="); number(memory.ullTotalPhys >> 20);
    text(" free="); number(memory.ullAvailPhys >> 20); text("\r\n");
  }
  cm = LoadLibraryW(L"cfgmgr32.dll");
  if (!cm) { text("LoadLibrary cfgmgr32 failed\r\n"); ExitProcess(2); }
  list_size = (void *)GetProcAddress(cm, "CM_Get_Device_ID_List_SizeW");
  list_ids = (void *)GetProcAddress(cm, "CM_Get_Device_ID_ListW");
  locate = (void *)GetProcAddress(cm, "CM_Locate_DevNodeW");
  node_status = (void *)GetProcAddress(cm, "CM_Get_DevNode_Status");
  node_property = (void *)GetProcAddress(cm, "CM_Get_DevNode_Registry_PropertyW");
  if (!list_size || !list_ids || !locate || !node_status) {
    text("Required Configuration Manager API unavailable\r\n"); ExitProcess(3);
  }
  startup.cb = sizeof(startup);
  if (CreateProcessW(L"X:\\Windows\\System32\\wpeinit.exe", NULL, NULL, NULL,
      FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &wpe_process)) {
    text("[WPEINIT] Started Plug and Play initialization\r\n");
  } else {
    text("[WPEINIT] CreateProcess failed error="); number(GetLastError()); text("\r\n");
  }
  text("Monitoring 30 seconds. Try a key; character text is not recorded.\r\n");
  for (unsigned sample = 0; sample < 6; sample++) {
    text("\r\nSample "); number(sample+1); text("\r\n"); inventory(FALSE);
    for (unsigned i = 0; i < 50; i++) { keys(); Sleep(100); }
  }
  text("[LAUREL USB DIAG DONE] key presses="); number(key_count); text("\r\n");
  disks(); // Read-only handles; no formatting, partition changes or raw writes.
  text("\r\n[LAUREL FINAL STORAGE INVENTORY]\r\n");
  inventory(TRUE); // Keep the UFS binding and compatible IDs visible for a photo.
  if (logfile != INVALID_HANDLE_VALUE) CloseHandle(logfile);
  if (wpe_process.hThread) CloseHandle(wpe_process.hThread);
  if (wpe_process.hProcess) CloseHandle(wpe_process.hProcess);
  ExitProcess(0);
}
