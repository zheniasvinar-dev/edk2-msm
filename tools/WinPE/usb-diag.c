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
static CONFIGRET (WINAPI *node_property2)(DEVINST, const DEVPROPKEY *, DEVPROPTYPE *, PBYTE, PULONG, ULONG);
// DEVPKEY_Device_ProblemStatus, from Devpkey.h: read-only start-failure context.
static const DEVPROPKEY problem_status_key = {
  {0x4340a6c5, 0x93fa, 0x4706, {0x97,0x2c,0x7b,0x64,0x80,0x08,0xa5,0xa7}}, 12
};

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
static void hex32(ULONG value) {
  static const char digits[] = "0123456789ABCDEF";
  char buffer[11] = "0x00000000";
  for (unsigned i = 0; i < 8; i++) buffer[9-i] = digits[(value >> (4*i)) & 15];
  text(buffer);
}
static void problem_status(DEVINST dev) {
  DEVPROPTYPE type = 0;
  ULONG size = sizeof(ULONG), status = 0;
  text("    ProblemStatus=");
  if (!node_property2) { text("unavailable API\r\n"); return; }
  CONFIGRET result = node_property2(dev, &problem_status_key, &type,
                                    (PBYTE)&status, &size, 0);
  if (result == CR_SUCCESS && type == DEVPROP_TYPE_NTSTATUS && size == sizeof(status)) {
    hex32(status); // Zero means no additional context, not a successful start.
  } else {
    text("unavailable CM="); number(result);
    text(" type="); hex32(type); text(" bytes="); number(size);
  }
  text("\r\n");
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
// Read-only configuration evidence. These APIs release handles, not resources.
static CONFIGRET (WINAPI *first_config)(PLOG_CONF, DEVINST, ULONG);
static CONFIGRET (WINAPI *next_resource)(PRES_DES, RES_DES, RESOURCEID, PRESOURCEID, ULONG);
static CONFIGRET (WINAPI *resource_size)(PULONG, RES_DES, ULONG);
static CONFIGRET (WINAPI *resource_read)(RES_DES, PVOID, ULONG, ULONG);
static CONFIGRET (WINAPI *free_resource_handle)(RES_DES);
static CONFIGRET (WINAPI *free_config_handle)(LOG_CONF);
static CONFIGRET (WINAPI *open_node_key)(DEVINST, REGSAM, ULONG, REGDISPOSITION, PHKEY, ULONG);
static LSTATUS (WINAPI *query_value)(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static LSTATUS (WINAPI *close_key)(HKEY);
static LSTATUS (WINAPI *open_key)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
static union { MEM_DES memory; IRQ_DES irq; BYTE bytes[1024]; } resource_data;
static union { DWORD value; WCHAR string[256]; BYTE bytes[512]; } registry_data;
static void hex64(ULONGLONG value) {
  static const char digits[] = "0123456789ABCDEF";
  char buffer[19] = "0x0000000000000000";
  for (unsigned i = 0; i < 16; i++) buffer[17-i] = digits[(value >> (4*i)) & 15];
  text(buffer);
}
static void configuration_resources(DEVINST dev, ULONG kind, const char *label) {
  LOG_CONF config;
  RES_DES previous = 0;
  CONFIGRET result;
  text("    Resources "); text(label); text(": ");
  if (!first_config || !next_resource || !resource_size || !resource_read ||
      !free_resource_handle || !free_config_handle) { text("unavailable API\r\n"); return; }
  result = first_config(&config, dev, kind);
  if (result != CR_SUCCESS) { text("unavailable CM="); number(result); text("\r\n"); return; }
  text("present (CM descriptors, not live Storport ConfigInfo)\r\n");
  for (unsigned count = 0; count < 32; count++) {
    RES_DES current;
    RESOURCEID type = 0;
    ULONG size = 0;
    result = next_resource(&current, previous ? previous : (RES_DES)config, ResType_All, &type, 0);
    if (previous) { free_resource_handle(previous); previous = 0; }
    if (result != CR_SUCCESS) {
      text("      enumeration CM="); number(result); text("\r\n"); break;
    }
    previous = current;
    text("      type="); number(type);
    result = resource_size(&size, current, 0);
    if (result == CR_SUCCESS && size <= sizeof(resource_data))
      result = resource_read(current, &resource_data, size, 0);
    text(" bytes="); number(size);
    if (result != CR_SUCCESS || size > sizeof(resource_data)) {
      text(" unavailable CM="); number(result); text("\r\n"); continue;
    }
    if (type == ResType_Mem && size >= sizeof(MEM_DES)) {
      text(" base="); hex64(resource_data.memory.MD_Alloc_Base);
      text(" end="); hex64(resource_data.memory.MD_Alloc_End);
      text(" flags="); hex32(resource_data.memory.MD_Flags);
    } else if (type == ResType_IRQ && size >= sizeof(IRQ_DES)) {
      text(" IRQ="); number(resource_data.irq.IRQD_Alloc_Num);
      text(" flags="); hex32(resource_data.irq.IRQD_Flags);
    } else text(" undecoded (short or unsupported descriptor)");
    text("\r\n");
    if (count == 31) text("      enumeration capped at 32; incomplete\r\n");
  }
  if (previous) free_resource_handle(previous);
  free_config_handle(config);
}
static void registry_value(HKEY key, const WCHAR *name, const char *label, BOOL dword) {
  DWORD type = 0, size = sizeof(registry_data);
  LSTATUS result = query_value(key, name, NULL, &type, registry_data.bytes, &size);
  text("      "); text(label); text("=");
  if (result != ERROR_SUCCESS || size > sizeof(registry_data)) {
    text("unavailable error="); number((DWORD)result);
  } else if (dword && type == REG_DWORD && size == sizeof(DWORD)) {
    hex32(registry_data.value);
  } else if (!dword && type == REG_SZ && size >= sizeof(WCHAR) && size % sizeof(WCHAR) == 0) {
    unsigned length = 0;
    while (length < size/sizeof(WCHAR) && registry_data.string[length]) length++;
    if (length == size/sizeof(WCHAR)) text("invalid unterminated REG_SZ");
    else wide(registry_data.string);
  } else { text("invalid type="); number(type); text(" bytes="); number(size); }
  text("\r\n");
}
static void storage_configuration(DEVINST dev) {
  ULONG type = 0, size = sizeof(ULONG), bus = 0;
  CONFIGRET result;
  HKEY key;
  text("[UFS CONFIG V41] read-only; missing values are not zero\r\n");
  result = node_property(dev, CM_DRP_LEGACYBUSTYPE, &type, &bus, &size, 0);
  text("    LegacyBusType=");
  if (result == CR_SUCCESS && type == REG_DWORD && size == sizeof(bus)) number(bus);
  else { text("unavailable CM="); number(result); }
  text(" (device property, not miniport ConfigInfo)\r\n");
  configuration_resources(dev, ALLOC_LOG_CONF, "allocated");
  configuration_resources(dev, BOOT_LOG_CONF, "boot");
  if (!open_node_key || !query_value || !close_key) { text("    Registry unavailable API\r\n"); return; }
  for (unsigned software = 0; software < 2; software++) {
    text(software ? "    Driver software key\r\n" : "    Device hardware key\r\n");
    result = open_node_key(dev, KEY_QUERY_VALUE, 0, RegDisposition_OpenExisting,
                          &key, software ? CM_REGISTRY_SOFTWARE : CM_REGISTRY_HARDWARE);
    if (result != CR_SUCCESS) { text("      unavailable CM="); number(result); text("\r\n"); continue; }
    if (software) {
      registry_value(key, L"InfPath", "InfPath", FALSE);
      registry_value(key, L"InfSection", "InfSection", FALSE);
      registry_value(key, L"DriverVersion", "DriverVersion", FALSE);
    } else {
      registry_value(key, L"FeatureFlags", "FeatureFlags", TRUE);
      registry_value(key, L"HSSeries", "HSSeries", TRUE);
    }
    close_key(key);
  }
  if (open_key) {
    LSTATUS status = open_key(HKEY_LOCAL_MACHINE,
      L"SYSTEM\\CurrentControlSet\\Services\\storufs\\Parameters\\Device", 0, KEY_QUERY_VALUE, &key);
    text("    Service Parameters/Device\r\n");
    if (status == ERROR_SUCCESS) {
      registry_value(key, L"FeatureFlags", "FeatureFlags", TRUE);
      registry_value(key, L"HSSeries", "HSSeries", TRUE);
      close_key(key);
    } else { text("      unavailable error="); number((DWORD)status); text("\r\n"); }
  }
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
  if (problem) problem_status(dev);
  if (details && node_property) {
    id_property(dev, CM_DRP_HARDWAREID, "Hardware IDs");
    id_property(dev, CM_DRP_COMPATIBLEIDS, "Compatible IDs");
    if (prefix(id, L"ACPI\\PRP0001\\") || prefix(id, L"ACPI\\QCOM24A5\\")) storage_configuration(dev);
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
    BOOL s = prefix(id, L"ACPI\\PRP0001") || prefix(id, L"ACPI\\QCOM24A5") || prefix(id, L"SCSI\\") || prefix(id, L"STORAGE\\");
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
  HMODULE cm, registry;
  STARTUPINFOW startup = {0};
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
  output = GetStdHandle(STD_OUTPUT_HANDLE);
  logfile = CreateFileW(L"X:\\laurel-usb-diag.log", FILE_APPEND_DATA,
    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  text("\r\n[LAUREL WINDOWS USB DIAGNOSTICS]\r\n");
  text("[LAUREL STORAGE STATUS V41] UFS resources and registry, read-only\r\n");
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
  node_property2 = (void *)GetProcAddress(cm, "CM_Get_DevNode_PropertyW");
  first_config = (void *)GetProcAddress(cm, "CM_Get_First_Log_Conf");
  next_resource = (void *)GetProcAddress(cm, "CM_Get_Next_Res_Des");
  resource_size = (void *)GetProcAddress(cm, "CM_Get_Res_Des_Data_Size");
  resource_read = (void *)GetProcAddress(cm, "CM_Get_Res_Des_Data");
  free_resource_handle = (void *)GetProcAddress(cm, "CM_Free_Res_Des_Handle");
  free_config_handle = (void *)GetProcAddress(cm, "CM_Free_Log_Conf_Handle");
  open_node_key = (void *)GetProcAddress(cm, "CM_Open_DevNode_Key");
  registry = LoadLibraryW(L"advapi32.dll");
  if (registry) {
    query_value = (void *)GetProcAddress(registry, "RegQueryValueExW");
    close_key = (void *)GetProcAddress(registry, "RegCloseKey");
    open_key = (void *)GetProcAddress(registry, "RegOpenKeyExW");
  }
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
