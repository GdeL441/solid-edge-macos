#define UNICODE
#define _UNICODE
#include <windows.h>
#include <winspool.h>
#include <stdio.h>
#include <stdlib.h>

int wmain(void)
{
    const wchar_t *name = L"Solid Edge PS Printer 3.0";
    HANDLE hPrinter = NULL;
    PRINTER_DEFAULTSW pd = { NULL, NULL, PRINTER_ALL_ACCESS };
    LONG sz;
    DEVMODEW *dm = NULL;
    HKEY hk = NULL;
    HDC hdc;
    LONG rc;

    if (!OpenPrinterW((LPWSTR)name, &hPrinter, &pd) && !OpenPrinterW((LPWSTR)name, &hPrinter, NULL))
    {
        fprintf(stderr, "OpenPrinterW failed: %lu\n", GetLastError());
        return 1;
    }

    sz = DocumentPropertiesW(NULL, hPrinter, (LPWSTR)name, NULL, NULL, 0);
    if (sz <= 0)
    {
        fprintf(stderr, "DocumentPropertiesW(size) failed: %ld (err=%lu)\n", sz, GetLastError());
        ClosePrinter(hPrinter);
        return 1;
    }

    dm = (DEVMODEW *)calloc(1, (size_t)sz);
    if (!dm)
    {
        ClosePrinter(hPrinter);
        return 1;
    }

    rc = DocumentPropertiesW(NULL, hPrinter, (LPWSTR)name, dm, NULL, DM_OUT_BUFFER);
    if (rc >= 0)
    {
        /* Request 1200 DPI instead of wineps.drv's 300 DPI default so PDF vector lines and shaded views stay crisp. */
        dm->dmFields |= DM_PRINTQUALITY | DM_YRESOLUTION;
        dm->dmPrintQuality = 1200;
        dm->dmYResolution = 1200;
        DocumentPropertiesW(NULL, hPrinter, (LPWSTR)name, dm, dm, DM_IN_BUFFER | DM_OUT_BUFFER);
    }
    ClosePrinter(hPrinter);
    if (rc < 0)
    {
        fprintf(stderr, "DocumentPropertiesW(DM_OUT_BUFFER) failed: %ld (err=%lu)\n", rc, GetLastError());
        free(dm);
        return 1;
    }

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"System\\CurrentControlSet\\Control\\Print\\Printers\\Solid Edge PS Printer 3.0",
                      0, KEY_SET_VALUE, &hk) == ERROR_SUCCESS)
    {
        RegSetValueExW(hk, L"Default DevMode", 0, REG_BINARY, (const BYTE *)dm, (DWORD)sz);
        RegCloseKey(hk);
    }
    free(dm);

    hdc = CreateDCW(L"WINSPOOL", name, NULL, NULL);
    if (!hdc)
    {
        fprintf(stderr, "CreateDCW failed: %lu\n", GetLastError());
        return 1;
    }
    printf("OK (%dx%d DPI)\n", GetDeviceCaps(hdc, LOGPIXELSX), GetDeviceCaps(hdc, LOGPIXELSY));
    DeleteDC(hdc);
    return 0;
}
