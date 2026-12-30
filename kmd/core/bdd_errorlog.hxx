/******************************Module*Header*******************************\
* Module Name: BDD_ErrorLog.hxx
*
* Basic Display Driver Logging Macros
*
*
* Copyright (c) 2010 Microsoft Corporation
*
\**************************************************************************/
#ifndef _BDD_ERRORLOG_HXX_
#define _BDD_ERRORLOG_HXX_

#define BDD_LOG_ERROR0(Msg) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, "[igfxkmd][ERR] " Msg "\n")
#define BDD_LOG_ERROR1(Msg,Param1) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, "[igfxkmd][ERR] " Msg "\n", (UINT64)(ULONG_PTR)(Param1))
#define BDD_LOG_ERROR2(Msg,Param1,Param2) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, "[igfxkmd][ERR] " Msg "\n", (UINT64)(ULONG_PTR)(Param1), (UINT64)(ULONG_PTR)(Param2))
#define BDD_LOG_ERROR3(Msg,Param1,Param2,Param3) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, "[igfxkmd][ERR] " Msg "\n", (UINT64)(ULONG_PTR)(Param1), (UINT64)(ULONG_PTR)(Param2), (UINT64)(ULONG_PTR)(Param3))
#define BDD_LOG_ERROR4(Msg,Param1,Param2,Param3,Param4) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, "[igfxkmd][ERR] " Msg "\n", (UINT64)(ULONG_PTR)(Param1), (UINT64)(ULONG_PTR)(Param2), (UINT64)(ULONG_PTR)(Param3), (UINT64)(ULONG_PTR)(Param4))

//
// Warnings
//

#define BDD_LOG_WARNING1(Msg,Param1) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_WARNING_LEVEL, "[igfxkmd][WARN] " Msg "\n", (UINT64)(ULONG_PTR)(Param1))

//
// Low resource logging macros.
//

#define BDD_LOG_LOW_RESOURCE0(Msg)

//
// Assertion logging macros.
//

#define BDD_LOG_ASSERTION0(Msg) NT_ASSERT(FALSE)
#define BDD_LOG_ASSERTION1(Msg,Param1) NT_ASSERT(FALSE)
#define BDD_LOG_ASSERTION3(Msg,Param1,Param2,Param3) NT_ASSERT(FALSE)
#define BDD_ASSERT(exp) {if (!(exp)) {BDD_LOG_ASSERTION0(#exp);}}

#if DBG
#define BDD_ASSERT_CHK(exp) BDD_ASSERT(exp)
#else
#define BDD_ASSERT_CHK(exp) {}
#endif


#endif  //_BDD_ERRORLOG_HXX_

