/* Shared by the SDK headers so they can be included from C++ (C linkage, C11/C++11 spelling of noreturn). */
#ifndef APPOTECH_CDEFS_H
#define APPOTECH_CDEFS_H
#ifdef __cplusplus
#define APX_BEGIN_DECLS extern "C" {
#define APX_END_DECLS }
#define APX_NORETURN [[noreturn]]
#else
#define APX_BEGIN_DECLS
#define APX_END_DECLS
#define APX_NORETURN _Noreturn
#endif
#endif
