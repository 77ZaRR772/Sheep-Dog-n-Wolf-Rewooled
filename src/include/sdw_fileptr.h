/* Pointer fields inside the level files' records (.WAR.DAV).
 *
 * The files store these fields as 32-bit offsets from the start of the file, and the original loaders overwrite them in
 * place with addresses. An address does not fit in 32 bits on a 64-bit target, so the game leaves
 * the offsets in place and resolves them when read: SDW_WARPTR(T) / SDW_DAVPTR(T) is a 4-byte field that behaves like a
 * T * (->, and conversion to T *). The record layouts and addresses stay those of the file.
 *
 * The bases are the loaded blobs of the current level (set by Load_WAR / Load_DAV); an offset of 0 is NULL.
 *
 * Runtime pointers (mods replacing a record's field with their own data, e.g. a scaled box list) don't sit inside
 * the blob: those go through a small pointer registry, and the field keeps 0x80000000 | handle instead of an
 * offset. The files' offsets never reach 0x80000000, so the high bit tells the two apart. */
#ifndef SDW_FILEPTR_H
#define SDW_FILEPTR_H

#include "sdw_types.h"

extern u8 *g_warFileBase; /* the WAR blob: offsets in .WAR records are from here */
extern u8 *g_davFileBase; /* the DAV blob: offsets in .DAV records are from here */

/* the registry behind the high-bit handles (modmgr.cpp) */
u32 SdwFilePtr_Register(void *p);
void *SdwFilePtr_FromRegistry(u32 handle);

template <class T, u8 **Base> struct SdwFilePtr {
    u32 off; /* the file offset, as stored in the file; 0 = none, 0x80000000 | n = registry handle n */
    T *get() const
    {
        if (off == 0)
            return 0;
        if (off & 0x80000000u)
            return (T *)SdwFilePtr_FromRegistry(off);
        return (T *)(*Base + off);
    }
    operator T *() const { return get(); }
    T *operator->() const { return get(); }
    template <class U> explicit operator U *() const { return (U *)get(); } /* (u8 *)ptr, as with a pointer */
    /* stores p as its offset when it is inside the blob (the game stores addresses inside the same file,
     * CineRecord.keyCursor), as a registry handle otherwise (runtime data) */
    SdwFilePtr &operator=(T *p)
    {
        uptr d;
        if (p == 0) {
            off = 0;
            return *this;
        }
        d = (uptr)p - (uptr)*Base;
        off = d < 0x80000000u ? (u32)d : SdwFilePtr_Register(p);
        return *this;
    }
};
#define SDW_WARPTR(T) SdwFilePtr<T, &g_warFileBase>
#define SDW_DAVPTR(T) SdwFilePtr<T, &g_davFileBase>

/* A 32-bit word of WAR / DAV data that holds a file offset, as an address (0 stays NULL) */
inline void *War_Resolve(uptr off) { return off ? g_warFileBase + off : 0; }
inline void *Dav_Resolve(uptr off) { return off ? g_davFileBase + off : 0; }

/* A 4-byte slot of file data that the game fills with a runtime object's address (CineTrack.obj): the game
 * stores a handle there, a number that stands for the address (0 = NULL), from one table for the whole session
 * (src/engine/load_war.cpp). SDW_OBJREF(T) behaves like a T *: ->, comparison, conversion, and assignment of a T *. */
u32 SdwObjRef_Handle(void *p); /* the handle for p, made once per address */
void *SdwObjRef_Address(u32 handle);

template <class T> struct SdwObjRef {
    u32 handle;
    T *get() const { return (T *)SdwObjRef_Address(handle); }
    operator T *() const { return get(); }
    T *operator->() const { return get(); }
    template <class U> explicit operator U *() const { return (U *)get(); } /* (Derived *)ref, as with a pointer */
    SdwObjRef &operator=(T *p)
    {
        handle = SdwObjRef_Handle(p);
        return *this;
    }
};
#define SDW_OBJREF(T) SdwObjRef<T>

#endif
