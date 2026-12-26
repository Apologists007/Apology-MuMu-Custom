#define COBJMACROS
#include <windows.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <wchar.h>

#pragma comment(lib, "d3dcompiler.lib")

int wmain(int argc, wchar_t **argv)
{
    if (argc != 5) return 2;
    const int binary = wcscmp(argv[1], L"--binary") == 0;
    char entry[80], profile[16] = "cs_5_0";
    if (!WideCharToMultiByte(CP_UTF8, 0, binary ? L"main" : argv[2], -1, entry, sizeof(entry), NULL, NULL)) return 2;
    if (binary && !WideCharToMultiByte(CP_UTF8, 0, argv[3], -1, profile, sizeof(profile), NULL, NULL)) return 2;
    ID3DBlob *shader = NULL, *errors = NULL, *packed = NULL;
    HRESULT hr = D3DCompileFromFile(binary ? argv[2] : argv[1], NULL, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, profile,
        D3DCOMPILE_OPTIMIZATION_LEVEL3 | (binary ? 0 : D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_WARNINGS_ARE_ERRORS),
        0, &shader, &errors);
    if (errors) {
        fwrite(ID3D10Blob_GetBufferPointer(errors), 1, ID3D10Blob_GetBufferSize(errors), stderr);
        ID3D10Blob_Release(errors);
    }
    if (FAILED(hr)) return 3;
    if (binary) {
        FILE *file = _wfopen(argv[4], L"wb");
        if (!file) {
            ID3D10Blob_Release(shader);
            return 5;
        }
        const size_t size = ID3D10Blob_GetBufferSize(shader);
        const size_t written = fwrite(ID3D10Blob_GetBufferPointer(shader), 1, size, file);
        ID3D10Blob_Release(shader);
        const int closed = fclose(file);
        return written != size || closed != 0;
    }
    D3D_SHADER_DATA data = { ID3D10Blob_GetBufferPointer(shader), ID3D10Blob_GetBufferSize(shader) };
    hr = D3DCompressShaders(1, &data, D3D_COMPRESS_SHADER_KEEP_ALL_PARTS, &packed);
    ID3D10Blob_Release(shader);
    if (FAILED(hr)) return 4;

    FILE *file = _wfopen(argv[3], L"w");
    if (!file) return 5;
    const unsigned char *bytes = ID3D10Blob_GetBufferPointer(packed);
    size_t size = ID3D10Blob_GetBufferSize(packed);
    fprintf(file, "static const unsigned char %ls[] = {", argv[4]);
    for (size_t i = 0; i < size; ++i) {
        if (i % 16 == 0) fputs("\n    ", file);
        fprintf(file, "0x%02x,", bytes[i]);
    }
    fputs("\n};\n", file);
    ID3D10Blob_Release(packed);
    return fclose(file) != 0;
}
