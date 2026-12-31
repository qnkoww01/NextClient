// Writes where the game crashed to cyber_crash.txt in the game folder
#ifdef _WIN32
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    int g_Written = 0;

    // "module.dll+offset" of an address
    void Describe(const void* address, char* out, size_t size)
    {
        HMODULE module = nullptr;
        char path[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCSTR>(address), &module))
        {
            GetModuleFileNameA(module, path, sizeof(path));
        }
        const char* name = std::strrchr(path, '\\');
        std::snprintf(out, size, "%s+0x%X", name ? name + 1 : path,
                      static_cast<unsigned>(reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(module)));
    }

    void Write(HANDLE file, const char* text)
    {
        DWORD written = 0;
        WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
    }

    LONG CALLBACK OnException(EXCEPTION_POINTERS* info)
    {
        const DWORD code = info->ExceptionRecord->ExceptionCode;
        if ((code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_PRIV_INSTRUCTION &&
             code != EXCEPTION_INT_DIVIDE_BY_ZERO) ||
            g_Written >= 10)
        {
            return EXCEPTION_CONTINUE_SEARCH;
        }
        g_Written++;

        HANDLE file = CreateFileA("cyber_crash.txt", FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        char place[MAX_PATH + 32];
        char line[MAX_PATH + 96];
        Describe(info->ExceptionRecord->ExceptionAddress, place, sizeof(place));
        std::snprintf(line, sizeof(line), "exception 0x%08lX at %s\r\n", code, place);
        Write(file, line);

        // Return addresses left on the stack show who called the crashing code
        const uintptr_t* stack = reinterpret_cast<const uintptr_t*>(info->ContextRecord->Esp);
        const uintptr_t* top = static_cast<const uintptr_t*>(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase);
        int found = 0;
        for (; stack < top && found < 24; stack++)
        {
            MEMORY_BASIC_INFORMATION memory;
            const void* value = reinterpret_cast<const void*>(*stack);
            if (VirtualQuery(value, &memory, sizeof(memory)) && memory.Type == MEM_IMAGE &&
                (memory.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            {
                Describe(value, place, sizeof(place));
                std::snprintf(line, sizeof(line), "  %s\r\n", place);
                Write(file, line);
                found++;
            }
        }

        CloseHandle(file);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    // Removed again when the DLL unloads
    struct Handler
    {
        void* handle = AddVectoredExceptionHandler(1, OnException);
        ~Handler() { RemoveVectoredExceptionHandler(handle); }
    } g_Handler;
} // namespace
#endif
