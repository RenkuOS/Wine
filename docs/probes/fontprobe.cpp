/* fontprobe: a GDI font's DirectWrite face, found in the system font collection (patch 32).
 *
 * A Windows program, built with llvm-mingw:
 *   x86_64-w64-mingw32-clang++ -O1 -Wall -municode -static -o fontprobe.exe fontprobe.cpp -ldwrite -lgdi32
 * Run under Wine: wine fontprobe.exe [face ...] (default: Verdana, Tahoma, Times New Roman,
 * Lucida Console, JUCE 8's default families).
 *
 * Makes the calls JUCE 8's last-resort typeface makes (getLastResortTypeface in
 * juce_DirectWriteTypeface_windows.cpp): a GDI font for a face name, its DirectWrite face through
 * IDWriteGdiInterop::CreateFontFaceFromHdc, then IDWriteFontCollection::GetFontFromFontFace on
 * the system collection. Prints what GDI picked, the face's file path and the lookup's result.
 * When the lookup fails, it makes the face again from the same file without the NT prefix
 * (\??\) and GDI's write time, and looks that up. PASS/FAIL per lookup; exit status = failed
 * first lookups.
 */
#include <windows.h>
#include <dwrite.h>
#include <stdio.h>

static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return c.QuadPart * 1000.0 / f.QuadPart;
}

static void file_path(IDWriteFontFace *face)
{
    UINT32 n = 1;
    IDWriteFontFile *file = NULL;
    const void *key;
    UINT32 key_size;
    IDWriteFontFileLoader *loader = NULL;
    IDWriteLocalFontFileLoader *local = NULL;
    WCHAR path[MAX_PATH * 2];

    if (FAILED(face->GetFiles(&n, &file)) || !file) { printf("  file: GetFiles failed\n"); return; }
    if (SUCCEEDED(file->GetReferenceKey(&key, &key_size)) && SUCCEEDED(file->GetLoader(&loader)) &&
        SUCCEEDED(loader->QueryInterface(__uuidof(IDWriteLocalFontFileLoader), (void **)&local)) &&
        SUCCEEDED(local->GetFilePathFromKey(key, key_size, path, ARRAYSIZE(path))))
        printf("  file: %ls (key %u bytes, index %u)\n", path, key_size, face->GetIndex());
    else
        printf("  file: not a local file\n");
    if (local) local->Release();
    if (loader) loader->Release();
    file->Release();
}

static int probe(IDWriteFactory *factory, const WCHAR *name)
{
    IDWriteGdiInterop *interop = NULL;
    IDWriteFontCollection *collection = NULL;
    IDWriteFontFace *face = NULL;
    IDWriteFont *font = NULL;
    WCHAR picked[LF_FACESIZE] = L"";
    UINT32 index;
    BOOL exists = FALSE;
    LOGFONTW lf = {};
    HDC dc = CreateCompatibleDC(NULL);
    HFONT hfont, old;
    HRESULT hr;
    int fail = 0;
    double t;

    /* As JUCE does it. */
    SetMapperFlags(dc, 0);
    SetMapMode(dc, MM_TEXT);
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfClipPrecision = CLIP_DEFAULT_PRECIS;
    lf.lfOutPrecision = OUT_OUTLINE_PRECIS;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
    lf.lfQuality = PROOF_QUALITY;
    lf.lfWeight = FW_NORMAL;
    lf.lfHeight = -256;
    lstrcpynW(lf.lfFaceName, name, LF_FACESIZE);
    hfont = CreateFontIndirectW(&lf);
    old = (HFONT)SelectObject(dc, hfont);
    GetTextFaceW(dc, LF_FACESIZE, picked);
    printf("%ls: GDI picked \"%ls\"\n", name, picked);

    factory->GetSystemFontCollection(&collection, FALSE);
    collection->FindFamilyName(name, &index, &exists);
    printf("  DirectWrite family \"%ls\": %s\n", name, exists ? "found" : "not found");

    if (FAILED(hr = factory->GetGdiInterop(&interop))) { printf("  GetGdiInterop: %#lx\n", hr); return 1; }
    if (FAILED(hr = interop->CreateFontFaceFromHdc(dc, &face)) || !face)
    {
        printf("FAIL CreateFontFaceFromHdc: %#lx\n", hr);
        fail = 1;
    }
    else
    {
        file_path(face);
        t = now_ms();
        hr = collection->GetFontFromFontFace(face, &font);
        printf("%s GetFontFromFontFace: %#lx (%.1f ms)\n", SUCCEEDED(hr) ? "PASS" : "FAIL", hr, now_ms() - t);
        if (FAILED(hr))
        {
            /* The same file without the NT prefix, with the write time from GDI's key. */
            IDWriteFontFile *file = NULL, *dos_file = NULL;
            IDWriteFontFace *dos_face = NULL;
            IDWriteFontFileLoader *loader = NULL;
            IDWriteLocalFontFileLoader *local = NULL;
            const void *key; UINT32 key_size, n = 1;
            WCHAR path[MAX_PATH * 2];
            FILETIME ft;

            fail = 1;
            face->GetFiles(&n, &file);
            file->GetReferenceKey(&key, &key_size);
            memcpy(&ft, key, sizeof(ft));
            file->GetLoader(&loader);
            loader->QueryInterface(__uuidof(IDWriteLocalFontFileLoader), (void **)&local);
            local->GetFilePathFromKey(key, key_size, path, ARRAYSIZE(path));
            if (!wcsncmp(path, L"\\??\\", 4) &&
                SUCCEEDED(factory->CreateFontFileReference(path + 4, &ft, &dos_file)) &&
                SUCCEEDED(factory->CreateFontFace(face->GetType(), 1, &dos_file, face->GetIndex(),
                                                  face->GetSimulations(), &dos_face)))
            {
                IDWriteFont *f2 = NULL;
                hr = collection->GetFontFromFontFace(dos_face, &f2);
                printf("%s   same file as %ls: %#lx\n", SUCCEEDED(hr) ? "PASS" : "FAIL", path + 4, hr);
                if (f2) f2->Release();
            }
            else printf("     could not recreate the face from the DOS path\n");
            if (dos_face) dos_face->Release();
            if (dos_file) dos_file->Release();
            local->Release(); loader->Release(); file->Release();
        }
    }

    if (font) font->Release();
    if (face) face->Release();
    interop->Release();
    collection->Release();
    SelectObject(dc, old);
    DeleteObject(hfont);
    DeleteDC(dc);
    return fail;
}

int wmain(int argc, WCHAR **argv)
{
    static const WCHAR *defaults[] = { L"Verdana", L"Tahoma", L"Times New Roman", L"Lucida Console" };
    IDWriteFactory *factory;
    int i, fails = 0;
    double t = now_ms();

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&factory)))
    {
        printf("FAIL DWriteCreateFactory\n");
        return 1;
    }
    {
        IDWriteFontCollection *c;
        factory->GetSystemFontCollection(&c, FALSE);
        printf("system collection: %u families, %.0f ms\n", c->GetFontFamilyCount(), now_ms() - t);
        c->Release();
    }
    if (argc > 1)
        for (i = 1; i < argc; i++) fails += probe(factory, argv[i]);
    else
        for (i = 0; i < 4; i++) fails += probe(factory, defaults[i]);
    factory->Release();
    return fails;
}
