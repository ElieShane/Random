#include <ntifs.h>

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS MapFileAsImageSection(
    _In_ PCUNICODE_STRING pPath,
    _Out_ PHANDLE phFile,
    _Out_ PHANDLE phSection,
    _Outptr_result_maybenull_ PVOID* ppMappedBase
)
{
    NTSTATUS status = STATUS_SUCCESS;

    HANDLE hFile = NULL;
    HANDLE hSection = NULL;

    PVOID mappedBase = NULL;
    SIZE_T viewSize = 0;

    OBJECT_ATTRIBUTES objAttr;
    IO_STATUS_BLOCK iosb = { 0 };

    // 1. Validate the pointers the caller gave us.
    if (pPath == NULL ||
        phFile == NULL ||
        phSection == NULL ||
        ppMappedBase == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    // 2. Set the outputs to a known-safe value right away,
    //    so the caller never sees garbage if we fail.
    *phFile = NULL;
    *phSection = NULL;
    *ppMappedBase = NULL;

    // 3. These Zw* calls require PASSIVE_LEVEL (the normal, lowest IRQL).
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        return STATUS_INVALID_DEVICE_STATE;
    }

    // 4. Validate the path string.
    if (pPath->Buffer == NULL ||
        pPath->Length == 0 ||
        pPath->Length > pPath->MaximumLength ||
        (pPath->Length % sizeof(WCHAR)) != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    InitializeObjectAttributes(
        &objAttr,
        (PUNICODE_STRING)pPath,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
        NULL,
        NULL
    );

    // 5. Open the image file.
    status = ZwOpenFile(
        &hFile,
        FILE_READ_DATA | FILE_EXECUTE | SYNCHRONIZE,
        &objAttr,
        &iosb,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE
    );

    if (!NT_SUCCESS(status))
    {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
            "MapFileAsImageSection: ZwOpenFile failed: 0x%08X\n", status);
        goto Cleanup;
    }

    // 6. Create the image section (SEC_IMAGE = "treat the file as an executable image").
    InitializeObjectAttributes(
        &objAttr,
        NULL,
        OBJ_KERNEL_HANDLE,
        NULL,
        NULL
    );

    status = ZwCreateSection(
        &hSection,
        SECTION_QUERY | SECTION_MAP_READ,
        &objAttr,
        NULL,
        PAGE_READONLY,
        SEC_IMAGE,
        hFile
    );

    if (!NT_SUCCESS(status))
    {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
            "MapFileAsImageSection: ZwCreateSection failed: 0x%08X\n", status);
        goto Cleanup;
    }

    // 7. Map the section into the current process.
    status = ZwMapViewOfSection(
        hSection,
        ZwCurrentProcess(),
        &mappedBase,
        0,
        0,
        NULL,
        &viewSize,
        ViewUnmap,
        0,
        PAGE_READONLY
    );

    if (!NT_SUCCESS(status))
    {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
            "MapFileAsImageSection: ZwMapViewOfSection failed: 0x%08X\n", status);
        goto Cleanup;
    }

    // 8. Success: hand ownership to the caller, then clear our locals
    //    so Cleanup below doesn't release what the caller now owns.
    *phFile = hFile;
    *phSection = hSection;
    *ppMappedBase = mappedBase;

    hFile = NULL;
    hSection = NULL;
    mappedBase = NULL;

Cleanup:

    // Only does anything on failure (on success everything is NULL).
    if (mappedBase != NULL)
    {
        NTSTATUS unmapStatus = ZwUnmapViewOfSection(ZwCurrentProcess(), mappedBase);

        if (!NT_SUCCESS(unmapStatus))
        {
            DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                "MapFileAsImageSection: Cleanup unmap failed: 0x%08X\n", unmapStatus);
        }

        mappedBase = NULL;
    }

    if (hSection != NULL)
    {
        ZwClose(hSection);
    }

    if (hFile != NULL)
    {
        ZwClose(hFile);
    }

    return status;
}