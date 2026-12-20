; The stand-in's entry point in the shape of the title's (MSVC's mainCRTStartup): sub rsp,28h; call (the security
; cookie in the title); add rsp,28h; jmp on to the C runtime's start-up, here the DLL's own. The loader must hook that
; start-up and leave these bytes as they are (harness.cpp checks them after the stand-in starts).
EXTERN _DllMainCRTStartup:PROC
.code
cookieStub PROC
    ret
cookieStub ENDP
fakeStart PROC
    sub rsp, 28h
    call cookieStub
    add rsp, 28h
    jmp _DllMainCRTStartup
fakeStart ENDP
END
