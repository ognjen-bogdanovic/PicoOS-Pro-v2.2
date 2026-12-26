/* wl_sec.c -- the Windows security model as far as programs look at it:
 * SIDs, ACLs, security descriptors and their SDDL text form, tokens,
 * plus the service manager and event-tracing entry points.
 *
 * Written from the documented data layouts.  PicoOS has one user and no
 * file permissions, so everything is "allowed": descriptors that are read
 * back say the Administrators group owns the object and Everyone has full
 * access; descriptors that are set are accepted.  The service manager does
 * not exist on PicoOS, so its functions fail with ERROR_ACCESS_DENIED the
 * way they do for a normal (non-admin) Windows user - installers then take
 * their per-user path instead of stopping.
 *
 * Layouts (x86):
 *   SID   u8 revision(1), u8 count, u8 authority[6] (big endian), u32 sub[count]
 *   ACL   u8 revision(2), u8 0, u16 size, u16 ace_count, u16 0, then ACEs
 *   ACE   u8 type, u8 flags, u16 size, u32 mask, SID
 *   SD    u8 revision(1), u8 0, u16 control, owner, group, sacl, dacl
 *         (pointers, or offsets from the start when control has 0x8000)
 */
#include "wl.h"

#define A(n) static u32 WINAPI n
typedef u32 (WINAPI *f10)(u32, u32, u32, u32, u32, u32, u32, u32, u32, u32);

#define SE_DACL_PRESENT   0x0004
#define SE_SACL_PRESENT   0x0010
#define SE_SELF_RELATIVE  0x8000

/* ------------------------------------------------------------ SIDs -- */
static u32 sid_size(const u8 *s) { return s ? 8u + 4u * s[1] : 0; }
static int sid_ok(const u8 *s) { return s && s[0] == 1 && s[1] <= 15; }

static u8 *sid_make(u32 auth, int n, const u32 *sub)
{
    u8 *s = wl_alloc(8 + 4 * n);
    s[0] = 1; s[1] = (u8)n;
    s[4] = (u8)(auth >> 24); s[5] = (u8)(auth >> 16); s[6] = (u8)(auth >> 8); s[7] = (u8)auth;
    for (int i = 0; i < n; i++) ((u32 *)(s + 8))[i] = sub[i];
    return s;
}

/* "S-1-5-32-544" or a well-known two-letter alias; 0 if not a SID */
static u8 *sid_parse(const char *t, const char **end)
{
    static const struct { const char *ab; u32 auth; int n; u32 sub[2]; } wk[] = {
        { "WD", 1, 1, { 0 } },        { "CO", 3, 1, { 0 } },        { "CG", 3, 1, { 1 } },
        { "OW", 3, 1, { 4 } },        { "IU", 5, 1, { 4 } },        { "SU", 5, 1, { 6 } },
        { "AN", 5, 1, { 7 } },        { "PS", 5, 1, { 10 } },       { "AU", 5, 1, { 11 } },
        { "RC", 5, 1, { 12 } },       { "SY", 5, 1, { 18 } },       { "LS", 5, 1, { 19 } },
        { "NS", 5, 1, { 20 } },       { "BA", 5, 2, { 32, 544 } },  { "BU", 5, 2, { 32, 545 } },
        { "BG", 5, 2, { 32, 546 } },  { "PU", 5, 2, { 32, 547 } },  { "AC", 15, 2, { 2, 1 } },
        { "LW", 16, 1, { 0x1000 } },  { "ME", 16, 1, { 0x2000 } },  { "HI", 16, 1, { 0x3000 } },
        { "SI", 16, 1, { 0x4000 } },  { "DA", 5, 2, { 21, 512 } },  { "DU", 5, 2, { 21, 513 } },
    };
    if ((t[0] == 'S' || t[0] == 's') && t[1] == '-') {
        const char *p = t + 2;
        if (*p != '1') return 0;
        p++;
        if (*p != '-') return 0;
        p++;
        u32 v[17]; int n = 0;
        while (n < 17 && *p >= '0' && *p <= '9') {
            u32 x = 0;
            while (*p >= '0' && *p <= '9') x = x * 10 + (u32)(*p++ - '0');
            v[n++] = x;
            if (*p == '-' && p[1] >= '0' && p[1] <= '9') p++; else break;
        }
        if (n < 1 || n > 16) return 0;
        if (end) *end = p;
        return sid_make(v[0], n - 1, v + 1);
    }
    for (u32 i = 0; i < sizeof wk / sizeof wk[0]; i++)
        if (t[0] == wk[i].ab[0] && t[1] == wk[i].ab[1]) {
            if (end) *end = t + 2;
            return sid_make(wk[i].auth, wk[i].n, wk[i].sub);
        }
    return 0;
}

static int sid_text(const u8 *s, char *o, int max)
{
    u32 auth = (u32)s[4] << 24 | (u32)s[5] << 16 | (u32)s[6] << 8 | s[7];
    int k = wl_snprintf(o, max, "S-%u-%u", s[0], auth);
    for (int i = 0; i < s[1] && k < max - 12; i++) k += wl_snprintf(o + k, max - k, "-%u", ((const u32 *)(s + 8))[i]);
    return k;
}

static WCHAR *wdup_local(const char *a)
{
    int n = (int)wl_strlen(a) + 1;
    WCHAR *w = wl_alloc((u32)n * 2);          /* LocalFree == wl_free */
    wl_a2w(a, -1, w, n);
    return w;
}

A(s_GetSidLengthRequired)(u32 n) { return 8 + 4 * (n & 0xFF); }
A(s_InitializeSid)(u8 *s, const u8 *auth, u32 n)
{
    if (!s || n > 15) { wl_set_error(87); return 0; }
    s[0] = 1; s[1] = (u8)n;
    for (int i = 0; i < 6; i++) s[2 + i] = auth ? auth[i] : 0;
    for (u32 i = 0; i < n; i++) ((u32 *)(s + 8))[i] = 0;
    return 1;
}
A(s_GetSidIdentifierAuthority)(u8 *s) { return (u32)(s + 2); }
A(s_GetSidSubAuthority)(u8 *s, u32 i) { return (u32)(s + 8 + 4 * i); }
A(s_GetSidSubAuthorityCount)(u8 *s) { return (u32)(s + 1); }
A(s_IsValidSid)(const u8 *s) { return sid_ok(s); }
A(s_GetLengthSid)(const u8 *s) { return sid_ok(s) ? sid_size(s) : 0; }
A(s_AllocateAndInitializeSid)(const u8 *auth, u32 n, u32 s0, u32 s1, u32 s2, u32 s3, u32 s4, u32 s5, u32 s6, u32 s7, u8 **out)
{
    if (!out || n > 8) { wl_set_error(87); return 0; }
    u32 sub[8] = { s0, s1, s2, s3, s4, s5, s6, s7 };
    u8 *s = sid_make(0, (int)n, sub);
    for (int i = 0; i < 6; i++) s[2 + i] = auth ? auth[i] : 0;
    *out = s;
    return 1;
}
A(s_FreeSid)(void *s) { wl_free(s); return 0; }
A(s_ConvertSidToStringSidW)(const u8 *s, WCHAR **out)
{
    if (!sid_ok(s) || !out) { wl_set_error(1337); return 0; }
    char t[200]; sid_text(s, t, sizeof t);
    *out = wdup_local(t);
    return 1;
}
A(s_ConvertSidToStringSidA)(const u8 *s, char **out)
{
    if (!sid_ok(s) || !out) { wl_set_error(1337); return 0; }
    char t[200]; sid_text(s, t, sizeof t);
    *out = wl_strdup(t);
    return 1;
}
A(s_ConvertStringSidToSidW)(const WCHAR *w, u8 **out)
{
    char t[200]; wl_w2a(w, -1, t, sizeof t);
    const char *e = 0;
    u8 *s = out ? sid_parse(t, &e) : 0;
    if (!s || *e) { if (s) wl_free(s); wl_set_error(1337); return 0; }
    *out = s;
    return 1;
}
A(s_ConvertStringSidToSidA)(const char *t, u8 **out)
{
    const char *e = 0;
    u8 *s = out ? sid_parse(t, &e) : 0;
    if (!s || *e) { if (s) wl_free(s); wl_set_error(1337); return 0; }
    *out = s;
    return 1;
}
A(s_LookupAccountSidW)(const WCHAR *sys, const u8 *sid, WCHAR *name, u32 *nn, WCHAR *dom, u32 *dn, u32 *use)
{
    (void)sys;
    if (!sid_ok(sid) || !nn || !dn) { wl_set_error(1332); return 0; }
    const char *nm = "pico", *dm = "PICOOS";
    u32 t = 1;                                               /* SidTypeUser */
    if (sid[7] == 1) { nm = "Everyone"; dm = ""; t = 5; }
    else if (sid[7] == 5 && sid[1] == 2 && ((const u32 *)(sid + 8))[0] == 32) { nm = "Administrators"; dm = "BUILTIN"; t = 4; }
    else if (sid[7] == 5 && sid[1] == 1 && ((const u32 *)(sid + 8))[0] == 18) { nm = "SYSTEM"; dm = "NT AUTHORITY"; t = 5; }
    u32 ln = (u32)wl_strlen(nm) + 1, ld = (u32)wl_strlen(dm) + 1;
    if (*nn < ln || *dn < ld || !name || !dom) { *nn = ln; *dn = ld; wl_set_error(122); return 0; }
    wl_a2w(nm, -1, name, (int)*nn); wl_a2w(dm, -1, dom, (int)*dn);
    *nn = ln - 1; *dn = ld - 1;
    if (use) *use = t;
    return 1;
}

/* ------------------------------------------------------------ ACLs -- */
static u32 acl_used(const u8 *acl)
{
    if (!acl) return 0;
    u32 at = 8, cnt = *(const u16 *)(acl + 4), size = *(const u16 *)(acl + 2);
    for (u32 i = 0; i < cnt && at + 4 <= size; i++) {
        u16 sz = *(const u16 *)(acl + at + 2);
        if (sz < 4) break;
        at += sz;
    }
    return at;
}
A(s_InitializeAcl)(u8 *acl, u32 len, u32 rev)
{
    if (!acl || len < 8 || len > 0xFFFF) { wl_set_error(122); return 0; }
    acl[0] = (u8)(rev ? rev : 2); acl[1] = 0;
    *(u16 *)(acl + 2) = (u16)(len & ~3u);
    *(u16 *)(acl + 4) = 0; *(u16 *)(acl + 6) = 0;
    return 1;
}
A(s_IsValidAcl)(const u8 *acl) { return acl && acl[0] >= 2 && acl[0] <= 4 && acl_used(acl) <= *(const u16 *)(acl + 2); }
A(s_GetAclInformation)(const u8 *acl, u32 *info, u32 len, u32 cls)
{
    if (!acl || !info) { wl_set_error(87); return 0; }
    if (cls == 1) { if (len < 4) { wl_set_error(122); return 0; } info[0] = acl[0]; return 1; }
    if (cls == 2) {
        if (len < 12) { wl_set_error(122); return 0; }
        u32 used = acl_used(acl), size = *(const u16 *)(acl + 2);
        info[0] = *(const u16 *)(acl + 4); info[1] = used; info[2] = size > used ? size - used : 0;
        return 1;
    }
    wl_set_error(87); return 0;
}
A(s_GetAce)(u8 *acl, u32 idx, u8 **ace)
{
    if (!acl || !ace || idx >= *(u16 *)(acl + 4)) { wl_set_error(87); return 0; }
    u32 at = 8;
    for (u32 i = 0; i < idx; i++) at += *(u16 *)(acl + at + 2);
    *ace = acl + at;
    return 1;
}
static int acl_append(u8 *acl, const u8 *aces, u32 len)
{
    u32 used = acl_used(acl), size = *(u16 *)(acl + 2);
    if (used + len > size) { wl_set_error(1344); return 0; }   /* ERROR_ALLOTTED_SPACE_EXCEEDED */
    memcpy(acl + used, aces, len);
    u32 n = 0;
    for (u32 at = 0; at + 4 <= len; n++) { u16 sz = *(const u16 *)(aces + at + 2); if (sz < 4) break; at += sz; }
    *(u16 *)(acl + 4) = (u16)(*(u16 *)(acl + 4) + n);
    return 1;
}
A(s_AddAce)(u8 *acl, u32 rev, u32 start, const u8 *list, u32 len)
{
    (void)rev; (void)start;
    if (!acl || !list) { wl_set_error(87); return 0; }
    return acl_append(acl, list, len);
}
static int add_ace(u8 *acl, u8 type, u8 flags, u32 mask, const u8 *sid)
{
    u8 b[8 + 68];
    u32 sl = sid_size(sid), n = 8 + sl;
    if (!sid_ok(sid)) { wl_set_error(1337); return 0; }
    b[0] = type; b[1] = flags; *(u16 *)(b + 2) = (u16)n; *(u32 *)(b + 4) = mask;
    memcpy(b + 8, sid, sl);
    return acl_append(acl, b, n);
}
A(s_AddAccessAllowedAce)(u8 *acl, u32 rev, u32 mask, const u8 *sid) { (void)rev; return add_ace(acl, 0, 0, mask, sid); }
A(s_AddAccessAllowedAceEx)(u8 *acl, u32 rev, u32 fl, u32 mask, const u8 *sid) { (void)rev; return add_ace(acl, 0, (u8)fl, mask, sid); }
A(s_AddAccessDeniedAce)(u8 *acl, u32 rev, u32 mask, const u8 *sid) { (void)rev; return add_ace(acl, 1, 0, mask, sid); }
A(s_AddAccessDeniedAceEx)(u8 *acl, u32 rev, u32 fl, u32 mask, const u8 *sid) { (void)rev; return add_ace(acl, 1, (u8)fl, mask, sid); }
A(s_DeleteAce)(u8 *acl, u32 idx)
{
    u8 *ace;
    if (!s_GetAce(acl, idx, &ace)) return 0;
    u32 sz = *(u16 *)(ace + 2), used = acl_used(acl);
    u32 at = (u32)(ace - acl);
    for (u32 i = at; i + sz < used; i++) acl[i] = acl[i + sz];
    *(u16 *)(acl + 4) = (u16)(*(u16 *)(acl + 4) - 1);
    return 1;
}

/* ------------------------------------------------- security descriptors -- */
static u8 *sd_part(const u8 *sd, int i)                  /* 0 owner, 1 group, 2 sacl, 3 dacl */
{
    if (!sd) return 0;
    u32 v = *(const u32 *)(sd + 4 + 4 * i);
    if (*(const u16 *)(sd + 2) & SE_SELF_RELATIVE) return v ? (u8 *)sd + v : 0;
    return (u8 *)v;
}
static u32 acl_size(const u8 *a) { return a ? *(const u16 *)(a + 2) : 0; }
static u32 sd_rel_size(const u8 *sd)
{
    return 20 + sid_size(sd_part(sd, 0)) + sid_size(sd_part(sd, 1)) + acl_size(sd_part(sd, 2)) + acl_size(sd_part(sd, 3));
}
/* a self-relative copy into `out` (size from sd_rel_size) */
static void sd_rel_build(u8 *out, u16 control, const u8 *own, const u8 *grp, const u8 *sacl, const u8 *dacl)
{
    memset(out, 0, 20);
    out[0] = 1;
    *(u16 *)(out + 2) = (u16)((control & ~(SE_DACL_PRESENT | SE_SACL_PRESENT)) | SE_SELF_RELATIVE |
                              (dacl ? SE_DACL_PRESENT : 0) | (sacl ? SE_SACL_PRESENT : 0));
    u32 at = 20;
    const u8 *src[4] = { own, grp, sacl, dacl };
    for (int i = 0; i < 4; i++) {
        if (!src[i]) continue;
        u32 n = i < 2 ? sid_size(src[i]) : acl_size(src[i]);
        memcpy(out + at, src[i], n);
        *(u32 *)(out + 4 + 4 * i) = at;
        at += n;
    }
}
static u8 *sd_rel_new(u16 control, const u8 *own, const u8 *grp, const u8 *sacl, const u8 *dacl, u32 *size)
{
    u32 n = 20 + sid_size(own) + sid_size(grp) + acl_size(sacl) + acl_size(dacl);
    u8 *sd = wl_alloc(n);
    sd_rel_build(sd, control, own, grp, sacl, dacl);
    if (size) *size = n;
    return sd;
}

A(s_InitializeSecurityDescriptor)(u8 *sd, u32 rev)
{
    if (!sd) { wl_set_error(87); return 0; }
    memset(sd, 0, 20); sd[0] = (u8)(rev ? rev : 1);
    return 1;
}
A(s_IsValidSecurityDescriptor)(const u8 *sd) { return sd && sd[0] == 1; }
A(s_GetSecurityDescriptorLength)(const u8 *sd) { return sd ? sd_rel_size(sd) : 0; }
A(s_GetSecurityDescriptorControl)(const u8 *sd, u16 *ctl, u32 *rev)
{
    if (!sd) { wl_set_error(87); return 0; }
    if (ctl) *ctl = *(const u16 *)(sd + 2);
    if (rev) *rev = sd[0];
    return 1;
}
A(s_SetSecurityDescriptorControl)(u8 *sd, u16 mask, u16 bits)
{
    if (!sd) { wl_set_error(87); return 0; }
    *(u16 *)(sd + 2) = (u16)((*(u16 *)(sd + 2) & ~mask) | (bits & mask));
    return 1;
}
static u32 get_part_acl(const u8 *sd, int i, u16 flag, u32 *present, u8 **acl, u32 *def)
{
    if (!sd) { wl_set_error(87); return 0; }
    u16 c = *(const u16 *)(sd + 2);
    if (present) *present = (c & flag) ? 1 : 0;
    if (acl) *acl = (c & flag) ? sd_part(sd, i) : 0;
    if (def) *def = (c & (flag << 1)) ? 1 : 0;
    return 1;
}
A(s_GetSecurityDescriptorDacl)(const u8 *sd, u32 *p, u8 **acl, u32 *d) { return get_part_acl(sd, 3, SE_DACL_PRESENT, p, acl, d); }
A(s_GetSecurityDescriptorSacl)(const u8 *sd, u32 *p, u8 **acl, u32 *d) { return get_part_acl(sd, 2, SE_SACL_PRESENT, p, acl, d); }
A(s_GetSecurityDescriptorOwner)(const u8 *sd, u8 **sid, u32 *d)
{
    if (!sd || !sid) { wl_set_error(87); return 0; }
    *sid = sd_part(sd, 0); if (d) *d = *(const u16 *)(sd + 2) & 1;
    return 1;
}
A(s_GetSecurityDescriptorGroup)(const u8 *sd, u8 **sid, u32 *d)
{
    if (!sd || !sid) { wl_set_error(87); return 0; }
    *sid = sd_part(sd, 1); if (d) *d = (*(const u16 *)(sd + 2) >> 1) & 1;
    return 1;
}
static u32 set_part(u8 *sd, int i, void *p, u16 flag, u32 present, u32 def)
{
    if (!sd || (*(u16 *)(sd + 2) & SE_SELF_RELATIVE)) { wl_set_error(1338); return 0; }
    *(u32 *)(sd + 4 + 4 * i) = present ? (u32)p : 0;
    u16 c = *(u16 *)(sd + 2);
    if (flag) c = (u16)(present ? (c | flag) : (c & ~flag));
    u16 df = flag ? (u16)(flag << 1) : (u16)(i == 0 ? 1 : 2);
    c = (u16)(def ? (c | df) : (c & ~df));
    *(u16 *)(sd + 2) = c;
    return 1;
}
A(s_SetSecurityDescriptorDacl)(u8 *sd, u32 present, u8 *acl, u32 def) { return set_part(sd, 3, acl, SE_DACL_PRESENT, present, def); }
A(s_SetSecurityDescriptorSacl)(u8 *sd, u32 present, u8 *acl, u32 def) { return set_part(sd, 2, acl, SE_SACL_PRESENT, present, def); }
A(s_SetSecurityDescriptorOwner)(u8 *sd, u8 *sid, u32 def) { return set_part(sd, 0, sid, 0, sid != 0, def); }
A(s_SetSecurityDescriptorGroup)(u8 *sd, u8 *sid, u32 def) { return set_part(sd, 1, sid, 0, sid != 0, def); }
A(s_MakeSelfRelativeSD)(const u8 *abs, u8 *rel, u32 *len)
{
    if (!abs || !len) { wl_set_error(87); return 0; }
    u32 n = sd_rel_size(abs);
    if (*len < n || !rel) { *len = n; wl_set_error(122); return 0; }
    sd_rel_build(rel, *(const u16 *)(abs + 2), sd_part(abs, 0), sd_part(abs, 1),
                 (*(const u16 *)(abs + 2) & SE_SACL_PRESENT) ? sd_part(abs, 2) : 0,
                 (*(const u16 *)(abs + 2) & SE_DACL_PRESENT) ? sd_part(abs, 3) : 0);
    return 1;
}

/* The descriptor every object on PicoOS has: owned by Administrators,
 * Everyone may do everything. */
static u8 *open_sd(u32 *size)
{
    static const u32 adm[2] = { 32, 544 };
    u8 *own = sid_make(5, 2, adm), *every = sid_make(1, 1, (const u32[]){ 0 });
    u8 acl[8 + 8 + 12];
    s_InitializeAcl(acl, sizeof acl, 2);
    add_ace(acl, 0, 3, 0x10000000, every);                 /* GENERIC_ALL, inherited by files+folders */
    u8 *sd = sd_rel_new(0, own, own, 0, acl, size);
    wl_free(own); wl_free(every);
    return sd;
}
static u32 give_sd(u32 info, u8 **own, u8 **grp, u8 **dacl, u8 **sacl, u8 **sdout)
{
    (void)info;
    u8 *sd = open_sd(0);
    if (own) *own = sd_part(sd, 0);
    if (grp) *grp = sd_part(sd, 1);
    if (dacl) *dacl = sd_part(sd, 3);
    if (sacl) *sacl = 0;
    if (sdout) *sdout = sd;              /* the caller LocalFree's it */
    return 0;                            /* ERROR_SUCCESS */
}
A(s_GetNamedSecurityInfoW)(const WCHAR *n, u32 type, u32 info, u8 **o, u8 **g, u8 **d, u8 **s, u8 **sd)
{ (void)n; (void)type; return give_sd(info, o, g, d, s, sd); }
A(s_GetNamedSecurityInfoA)(const char *n, u32 type, u32 info, u8 **o, u8 **g, u8 **d, u8 **s, u8 **sd)
{ (void)n; (void)type; return give_sd(info, o, g, d, s, sd); }
A(s_GetSecurityInfo)(u32 h, u32 type, u32 info, u8 **o, u8 **g, u8 **d, u8 **s, u8 **sd)
{ (void)h; (void)type; return give_sd(info, o, g, d, s, sd); }
A(s_SetNamedSecurityInfoW)(const WCHAR *n, u32 t, u32 i, void *o, void *g, void *d, void *s)
{ (void)n; (void)t; (void)i; (void)o; (void)g; (void)d; (void)s; return 0; }
A(s_SetSecurityInfo)(u32 h, u32 t, u32 i, void *o, void *g, void *d, void *s)
{ (void)h; (void)t; (void)i; (void)o; (void)g; (void)d; (void)s; return 0; }
A(s_GetKernelObjectSecurity)(u32 h, u32 info, u8 *sd, u32 len, u32 *need)
{
    (void)h; (void)info;
    u32 n; u8 *s = open_sd(&n);
    if (need) *need = n;
    if (!sd || len < n) { wl_free(s); wl_set_error(122); return 0; }
    memcpy(sd, s, n); wl_free(s);
    return 1;
}
A(s_SetKernelObjectSecurity)(u32 h, u32 info, void *sd) { (void)h; (void)info; (void)sd; return 1; }

/* ---------------------------------------------------------- trustees -- */
/* TRUSTEE_W: multiple(4) op(4) form(4) type(4) name(4)
 * EXPLICIT_ACCESS_W: permissions(4) mode(4) inheritance(4) TRUSTEE_W(20) */
A(s_BuildTrusteeWithSidW)(u32 *t, void *sid) { if (t) { t[0] = 0; t[1] = 0; t[2] = 0; t[3] = 0; t[4] = (u32)sid; } return 0; }
A(s_BuildTrusteeWithNameW)(u32 *t, void *nm) { if (t) { t[0] = 0; t[1] = 0; t[2] = 1; t[3] = 0; t[4] = (u32)nm; } return 0; }
A(s_BuildExplicitAccessWithNameW)(u32 *e, void *nm, u32 perm, u32 mode, u32 inh)
{
    if (e) { e[0] = perm; e[1] = mode; e[2] = inh; s_BuildTrusteeWithNameW(e + 3, nm); }
    return 0;
}
static u8 *trustee_sid(const u32 *t, int *temp)
{
    *temp = 0;
    if (t[2] == 0) return (u8 *)t[4];                         /* TRUSTEE_IS_SID */
    if (t[2] == 1 && t[4]) {                                  /* a name: SID text, alias or account */
        char a[80]; wl_w2a((const WCHAR *)t[4], -1, a, sizeof a);
        const char *e = 0;
        u8 *s = sid_parse(a, &e);
        if (!s || *e) {
            if (s) wl_free(s);
            static const u32 adm[2] = { 32, 544 };
            s = !wl_stricmp(a, "EVERYONE") ? sid_make(1, 1, (const u32[]){ 0 }) : sid_make(5, 2, adm);
        }
        *temp = 1;
        return s;
    }
    return 0;
}
static u32 entries_to_acl(u32 n, const u32 *ea, const u8 *old, u8 **out)
{
    u32 room = 8 + acl_used(old) + n * (8 + 68);
    u8 *acl = wl_alloc(room);
    s_InitializeAcl(acl, room, 2);
    for (u32 i = 0; ea && i < n; i++, ea += 8) {
        int tmp; u8 *sid = trustee_sid(ea + 3, &tmp);
        if (!sid_ok(sid)) { if (tmp) wl_free(sid); continue; }
        u32 mode = ea[1];
        if (mode == 1 || mode == 2) add_ace(acl, 0, (u8)ea[2], ea[0], sid);       /* GRANT / SET */
        else if (mode == 3) add_ace(acl, 1, (u8)ea[2], ea[0], sid);               /* DENY */
        if (tmp) wl_free(sid);
    }
    if (old) acl_append(acl, old + 8, acl_used(old) - 8);
    *(u16 *)(acl + 2) = (u16)acl_used(acl);
    *out = acl;
    return 0;
}
A(s_SetEntriesInAclW)(u32 n, const u32 *ea, const u8 *old, u8 **out)
{
    if (!out) return 87;
    return entries_to_acl(n, ea, old, out);
}
A(s_BuildSecurityDescriptorW)(u32 *own, u32 *grp, u32 na, const u32 *ea, u32 nu, const u32 *au, void *old, u32 *size, u8 **out)
{
    (void)nu; (void)au; (void)old;
    if (!out) return 87;
    u8 *dacl = 0;
    entries_to_acl(na, ea, 0, &dacl);
    int t1 = 0, t2 = 0;
    u8 *o = own ? trustee_sid(own, &t1) : 0, *g = grp ? trustee_sid(grp, &t2) : 0;
    *out = sd_rel_new(0, sid_ok(o) ? o : 0, sid_ok(g) ? g : 0, 0, dacl, size);
    if (t1) wl_free(o);
    if (t2) wl_free(g);
    wl_free(dacl);
    return 0;
}

/* -------------------------------------------------------------- SDDL -- */
static const struct { const char *ab; u32 v; } rights[] = {
    { "GA", 0x10000000 }, { "GR", 0x80000000 }, { "GW", 0x40000000 }, { "GX", 0x20000000 },
    { "FA", 0x1F01FF }, { "FR", 0x120089 }, { "FW", 0x120116 }, { "FX", 0x1200A0 },
    { "KA", 0xF003F }, { "KR", 0x20019 }, { "KW", 0x20006 }, { "KX", 0x20019 },
    { "RC", 0x20000 }, { "SD", 0x10000 }, { "WD", 0x40000 }, { "WO", 0x80000 },
    { "CC", 1 }, { "DC", 2 }, { "LC", 4 }, { "SW", 8 }, { "RP", 0x10 }, { "WP", 0x20 },
    { "DT", 0x40 }, { "LO", 0x80 }, { "CR", 0x100 }, { "NW", 1 }, { "NR", 2 }, { "NX", 4 },
};
static const struct { const char *ab; u8 v; } aceflags[] = {
    { "OI", 1 }, { "CI", 2 }, { "NP", 4 }, { "IO", 8 }, { "ID", 0x10 }, { "SA", 0x40 }, { "FA", 0x80 },
};
/* parse "(A;OICI;GA;;;BA)" ACEs after "D:" or "S:" into acl; returns the end */
static const char *sddl_acl(const char *p, u8 *acl, u16 *ctl, int sacl)
{
    while (*p && *p != '(' && !(p[1] == ':' && (p[0] == 'O' || p[0] == 'G' || p[0] == 'D' || p[0] == 'S'))) {
        if (p[0] == 'P') *ctl |= sacl ? 0x2000 : 0x1000;               /* protected */
        p++;
    }
    while (*p == '(') {
        p++;
        char f[6][80]; int fi = 0, k = 0;
        for (int i = 0; i < 6; i++) f[i][0] = 0;
        while (*p && *p != ')') {
            if (*p == ';') { f[fi][k] = 0; if (fi < 5) fi++; k = 0; p++; continue; }
            if (k < 79) f[fi][k++] = *p;
            p++;
        }
        f[fi][k] = 0;
        if (*p == ')') p++;
        u8 type = !wl_strcmp(f[0], "A") ? 0 : !wl_strcmp(f[0], "D") ? 1 : !wl_strcmp(f[0], "AU") ? 2 :
                  !wl_strcmp(f[0], "ML") ? 0x11 : 0xFF;
        if (type == 0xFF) continue;
        u8 fl = 0;
        for (const char *q = f[1]; q[0] && q[1]; q += 2)
            for (u32 i = 0; i < sizeof aceflags / sizeof aceflags[0]; i++)
                if (q[0] == aceflags[i].ab[0] && q[1] == aceflags[i].ab[1]) fl |= aceflags[i].v;
        u32 mask = 0;
        if (f[2][0] == '0' && (f[2][1] == 'x' || f[2][1] == 'X')) mask = (u32)wl_strtol(f[2], 0, 16);
        else if (f[2][0] >= '0' && f[2][0] <= '9') mask = (u32)wl_strtol(f[2], 0, 10);
        else for (const char *q = f[2]; q[0] && q[1]; q += 2)
            for (u32 i = 0; i < sizeof rights / sizeof rights[0]; i++)
                if (q[0] == rights[i].ab[0] && q[1] == rights[i].ab[1]) { mask |= rights[i].v; break; }
        const char *e = 0;
        u8 *sid = sid_parse(f[5], &e);
        if (sid) { add_ace(acl, type, fl, mask, sid); wl_free(sid); }
    }
    return p;
}
static u8 *sddl_parse(const char *p, u32 *size)
{
    u8 *own = 0, *grp = 0;
    u8 *dacl = wl_alloc(2048), *sacl = wl_alloc(512);
    int hd = 0, hs = 0;
    u16 ctl = 0;
    s_InitializeAcl(dacl, 2048, 2); s_InitializeAcl(sacl, 512, 2);
    while (*p) {
        if (p[1] == ':' && (p[0] == 'O' || p[0] == 'G')) {
            const char *e = p + 2;
            u8 *s = sid_parse(p + 2, &e);
            if (p[0] == 'O') { if (own) wl_free(own); own = s; } else { if (grp) wl_free(grp); grp = s; }
            p = e > p + 2 ? e : p + 2;
        } else if (p[1] == ':' && p[0] == 'D') { hd = 1; p = sddl_acl(p + 2, dacl, &ctl, 0); }
        else if (p[1] == ':' && p[0] == 'S') { hs = 1; p = sddl_acl(p + 2, sacl, &ctl, 1); }
        else p++;
    }
    *(u16 *)(dacl + 2) = (u16)acl_used(dacl);
    *(u16 *)(sacl + 2) = (u16)acl_used(sacl);
    u8 *sd = sd_rel_new(ctl, own, grp, hs ? sacl : 0, hd ? dacl : 0, size);
    if (own) wl_free(own);
    if (grp) wl_free(grp);
    wl_free(dacl); wl_free(sacl);
    return sd;
}
A(s_ConvertStringSecurityDescriptorToSecurityDescriptorW)(const WCHAR *w, u32 rev, u8 **out, u32 *size)
{
    (void)rev;
    if (!w || !out) { wl_set_error(87); return 0; }
    char *a = wl_w2a_dup(w);
    *out = sddl_parse(a, size);
    wl_free(a);
    return 1;
}
A(s_ConvertStringSecurityDescriptorToSecurityDescriptorA)(const char *a, u32 rev, u8 **out, u32 *size)
{
    (void)rev;
    if (!a || !out) { wl_set_error(87); return 0; }
    *out = sddl_parse(a, size);
    return 1;
}
static void sddl_acl_text(const u8 *acl, char *o, int max, int *k)
{
    u32 n = *(const u16 *)(acl + 4), at = 8;
    for (u32 i = 0; i < n && *k < max - 120; i++) {
        const u8 *ace = acl + at;
        const char *ty = ace[0] == 0 ? "A" : ace[0] == 1 ? "D" : ace[0] == 2 ? "AU" : ace[0] == 0x11 ? "ML" : "A";
        char fl[20] = ""; int fk = 0;
        for (u32 j = 0; j < sizeof aceflags / sizeof aceflags[0]; j++)
            if (ace[1] & aceflags[j].v) { fl[fk++] = aceflags[j].ab[0]; fl[fk++] = aceflags[j].ab[1]; }
        fl[fk] = 0;
        char st[200]; sid_text(ace + 8, st, sizeof st);
        *k += wl_snprintf(o + *k, max - *k, "(%s;%s;0x%x;;;%s)", ty, fl, *(const u32 *)(ace + 4), st);
        at += *(const u16 *)(ace + 2);
    }
}
A(s_ConvertSecurityDescriptorToStringSecurityDescriptorW)(const u8 *sd, u32 rev, u32 info, WCHAR **out, u32 *len)
{
    (void)rev;
    if (!sd || !out) { wl_set_error(87); return 0; }
    char *o = wl_alloc(4096); int k = 0;
    char st[200];
    const u8 *p;
    if ((info & 1) && (p = sd_part(sd, 0))) { sid_text(p, st, sizeof st); k += wl_snprintf(o + k, 4096 - k, "O:%s", st); }
    if ((info & 2) && (p = sd_part(sd, 1))) { sid_text(p, st, sizeof st); k += wl_snprintf(o + k, 4096 - k, "G:%s", st); }
    if ((info & 4) && (*(const u16 *)(sd + 2) & SE_DACL_PRESENT)) {
        p = sd_part(sd, 3);
        if (!p) k += wl_snprintf(o + k, 4096 - k, "D:NO_ACCESS_CONTROL");
        else { k += wl_snprintf(o + k, 4096 - k, "D:"); sddl_acl_text(p, o, 4096, &k); }
    }
    if ((info & 8) && (*(const u16 *)(sd + 2) & SE_SACL_PRESENT) && (p = sd_part(sd, 2))) {
        k += wl_snprintf(o + k, 4096 - k, "S:"); sddl_acl_text(p, o, 4096, &k);
    }
    *out = wdup_local(o);
    if (len) *len = (u32)k + 1;
    wl_free(o);
    return 1;
}

/* ------------------------------------------------------------ tokens -- */
A(s_DuplicateTokenEx)(u32 t, u32 acc, void *attr, u32 lvl, u32 type, u32 *out)
{ (void)acc; (void)attr; (void)lvl; (void)type; if (!out) { wl_set_error(87); return 0; } *out = t ? t : 0x7801; return 1; }
A(s_DuplicateToken)(u32 t, u32 lvl, u32 *out) { (void)lvl; if (!out) { wl_set_error(87); return 0; } *out = t ? t : 0x7801; return 1; }
A(s_ImpersonateLoggedOnUser)(u32 t) { (void)t; return 1; }
A(s_ImpersonateSelf)(u32 l) { (void)l; return 1; }
A(s_RevertToSelf)(void) { return 1; }
A(s_SetThreadToken)(u32 *th, u32 t) { (void)th; (void)t; return 1; }
A(s_CreateProcessAsUserW)(u32 tok, u32 app, u32 cmd, u32 pa, u32 ta, u32 inh, u32 fl, u32 env, u32 dir, u32 si, u32 pi)
{
    (void)tok;
    f10 cp = (f10)wl_builtin("kernel32.dll", "CreateProcessW");
    return cp ? cp(app, cmd, pa, ta, inh, fl, env, dir, si, pi) : 0;
}
A(s_CreateProcessAsUserA)(u32 tok, u32 app, u32 cmd, u32 pa, u32 ta, u32 inh, u32 fl, u32 env, u32 dir, u32 si, u32 pi)
{
    (void)tok;
    f10 cp = (f10)wl_builtin("kernel32.dll", "CreateProcessA");
    return cp ? cp(app, cmd, pa, ta, inh, fl, env, dir, si, pi) : 0;
}
A(s_CreateProcessWithTokenW)(u32 tok, u32 logon, u32 app, u32 cmd, u32 fl, u32 env, u32 dir, u32 si, u32 pi)
{
    (void)tok; (void)logon;
    f10 cp = (f10)wl_builtin("kernel32.dll", "CreateProcessW");
    return cp ? cp(app, cmd, 0, 0, 0, fl, env, dir, si, pi) : 0;
}

/* ------------------------------------------------- service manager -- */
/* PicoOS has no services: the manager answers like Windows does for a
 * user without admin rights. */
A(s_OpenSCManagerW)(u32 m, u32 d, u32 a) { (void)m; (void)d; (void)a; wl_set_error(5); return 0; }
A(s_NoSvc1)(u32 a) { (void)a; wl_set_error(6); return 0; }
A(s_NoSvc2)(u32 a, u32 b) { (void)a; (void)b; wl_set_error(6); return 0; }
A(s_NoSvc3)(u32 a, u32 b, u32 c) { (void)a; (void)b; (void)c; wl_set_error(6); return 0; }
A(s_NoSvc4)(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; wl_set_error(6); return 0; }
A(s_NoSvc5)(u32 a, u32 b, u32 c, u32 d, u32 e) { (void)a; (void)b; (void)c; (void)d; (void)e; wl_set_error(6); return 0; }
A(s_ChangeServiceConfigW)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i, u32 j, u32 k)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; wl_set_error(6); return 0; }
A(s_CreateServiceW)(u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h, u32 i, u32 j, u32 k, u32 l, u32 m)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; (void)m; wl_set_error(6); return 0; }
A(s_StartServiceCtrlDispatcherW)(void *t) { (void)t; wl_set_error(1063); return 0; }   /* not started as a service */

/* --------------------------------------------------- event tracing -- */
/* Nobody listens on PicoOS: registering works, events go nowhere.
 * TRACEHANDLE is 64-bit, so it takes two stack slots in stdcall. */
A(s_RegisterTraceGuidsW)(u32 cb, u32 ctx, u32 g, u32 n, u32 r, u32 mof, u32 res, u32 *h)
{ (void)cb; (void)ctx; (void)g; (void)n; (void)r; (void)mof; (void)res; if (h) { h[0] = 0x7803; h[1] = 0; } return 0; }
A(s_UnregisterTraceGuids)(u32 lo, u32 hi) { (void)lo; (void)hi; return 0; }
A(s_TraceEvent)(u32 lo, u32 hi, void *e) { (void)lo; (void)hi; (void)e; return 0; }
static unsigned long long WINAPI s_GetTraceLoggerHandle(void *b) { (void)b; wl_set_error(6); return 0; }
A(s_GetTraceEnable2)(u32 lo, u32 hi) { (void)lo; (void)hi; return 0; }
A(s_EventWrite)(u32 lo, u32 hi, void *d, u32 n, void *p) { (void)lo; (void)hi; (void)d; (void)n; (void)p; return 0; }
A(s_EventWriteTransfer)(u32 lo, u32 hi, void *d, void *a, void *r, u32 n, void *p) { (void)lo; (void)hi; (void)d; (void)a; (void)r; (void)n; (void)p; return 0; }
A(s_EventRegister)(void *g, void *cb, void *ctx, u32 *h) { (void)g; (void)cb; (void)ctx; if (h) { h[0] = 0x7804; h[1] = 0; } return 0; }
A(s_EventUnregister)(u32 lo, u32 hi) { (void)lo; (void)hi; return 0; }
A(s_EventEnabled)(u32 lo, u32 hi, void *d) { (void)lo; (void)hi; (void)d; return 0; }

/* bcryptprimitives.dll: the random source of Chromium-based programs
 * (they stop with a CHECK when it cannot be loaded) */
A(s_ProcessPrng)(u8 *b, u32 n) { for (u32 i = 0; i < n; i++) b[i] = (u8)api->rand(); return 1; }

#define E(n, f) { n, (void *)f }
const wl_export_t wl_exp_sec[] = {
    E("GetSidLengthRequired", s_GetSidLengthRequired), E("InitializeSid", s_InitializeSid),
    E("GetSidIdentifierAuthority", s_GetSidIdentifierAuthority), E("GetSidSubAuthority", s_GetSidSubAuthority),
    E("GetSidSubAuthorityCount", s_GetSidSubAuthorityCount), E("IsValidSid", s_IsValidSid), E("GetLengthSid", s_GetLengthSid),
    E("AllocateAndInitializeSid", s_AllocateAndInitializeSid), E("FreeSid", s_FreeSid),
    E("ConvertSidToStringSidW", s_ConvertSidToStringSidW), E("ConvertSidToStringSidA", s_ConvertSidToStringSidA),
    E("ConvertStringSidToSidW", s_ConvertStringSidToSidW), E("ConvertStringSidToSidA", s_ConvertStringSidToSidA),
    E("LookupAccountSidW", s_LookupAccountSidW),
    E("InitializeAcl", s_InitializeAcl), E("IsValidAcl", s_IsValidAcl), E("GetAclInformation", s_GetAclInformation),
    E("GetAce", s_GetAce), E("AddAce", s_AddAce), E("DeleteAce", s_DeleteAce),
    E("AddAccessAllowedAce", s_AddAccessAllowedAce), E("AddAccessAllowedAceEx", s_AddAccessAllowedAceEx),
    E("AddAccessDeniedAce", s_AddAccessDeniedAce), E("AddAccessDeniedAceEx", s_AddAccessDeniedAceEx),
    E("InitializeSecurityDescriptor", s_InitializeSecurityDescriptor), E("IsValidSecurityDescriptor", s_IsValidSecurityDescriptor),
    E("GetSecurityDescriptorLength", s_GetSecurityDescriptorLength), E("GetSecurityDescriptorControl", s_GetSecurityDescriptorControl),
    E("SetSecurityDescriptorControl", s_SetSecurityDescriptorControl),
    E("GetSecurityDescriptorDacl", s_GetSecurityDescriptorDacl), E("GetSecurityDescriptorSacl", s_GetSecurityDescriptorSacl),
    E("GetSecurityDescriptorOwner", s_GetSecurityDescriptorOwner), E("GetSecurityDescriptorGroup", s_GetSecurityDescriptorGroup),
    E("SetSecurityDescriptorDacl", s_SetSecurityDescriptorDacl), E("SetSecurityDescriptorSacl", s_SetSecurityDescriptorSacl),
    E("SetSecurityDescriptorOwner", s_SetSecurityDescriptorOwner), E("SetSecurityDescriptorGroup", s_SetSecurityDescriptorGroup),
    E("MakeSelfRelativeSD", s_MakeSelfRelativeSD),
    E("GetNamedSecurityInfoW", s_GetNamedSecurityInfoW), E("GetNamedSecurityInfoA", s_GetNamedSecurityInfoA),
    E("GetSecurityInfo", s_GetSecurityInfo), E("SetNamedSecurityInfoW", s_SetNamedSecurityInfoW),
    E("SetSecurityInfo", s_SetSecurityInfo), E("GetKernelObjectSecurity", s_GetKernelObjectSecurity),
    E("SetKernelObjectSecurity", s_SetKernelObjectSecurity),
    E("BuildTrusteeWithSidW", s_BuildTrusteeWithSidW), E("BuildTrusteeWithNameW", s_BuildTrusteeWithNameW),
    E("BuildExplicitAccessWithNameW", s_BuildExplicitAccessWithNameW), E("SetEntriesInAclW", s_SetEntriesInAclW),
    E("BuildSecurityDescriptorW", s_BuildSecurityDescriptorW),
    E("ConvertStringSecurityDescriptorToSecurityDescriptorW", s_ConvertStringSecurityDescriptorToSecurityDescriptorW),
    E("ConvertStringSecurityDescriptorToSecurityDescriptorA", s_ConvertStringSecurityDescriptorToSecurityDescriptorA),
    E("ConvertSecurityDescriptorToStringSecurityDescriptorW", s_ConvertSecurityDescriptorToStringSecurityDescriptorW),
    E("DuplicateTokenEx", s_DuplicateTokenEx), E("DuplicateToken", s_DuplicateToken),
    E("ImpersonateLoggedOnUser", s_ImpersonateLoggedOnUser), E("ImpersonateSelf", s_ImpersonateSelf),
    E("RevertToSelf", s_RevertToSelf), E("SetThreadToken", s_SetThreadToken),
    E("CreateProcessAsUserW", s_CreateProcessAsUserW), E("CreateProcessAsUserA", s_CreateProcessAsUserA),
    E("CreateProcessWithTokenW", s_CreateProcessWithTokenW),
    E("OpenSCManagerW", s_OpenSCManagerW), E("OpenSCManagerA", s_OpenSCManagerW),
    E("OpenServiceW", s_NoSvc3), E("OpenServiceA", s_NoSvc3), E("CreateServiceW", s_CreateServiceW),
    E("CreateServiceA", s_CreateServiceW), E("DeleteService", s_NoSvc1),
    E("ChangeServiceConfigW", s_ChangeServiceConfigW), E("ChangeServiceConfig2W", s_NoSvc3),
    E("QueryServiceConfigW", s_NoSvc4), E("QueryServiceStatus", s_NoSvc2), E("QueryServiceStatusEx", s_NoSvc5),
    E("StartServiceW", s_NoSvc3), E("ControlService", s_NoSvc3), E("StartServiceCtrlDispatcherW", s_StartServiceCtrlDispatcherW),
    E("RegisterTraceGuidsW", s_RegisterTraceGuidsW), E("UnregisterTraceGuids", s_UnregisterTraceGuids),
    E("TraceEvent", s_TraceEvent), E("GetTraceLoggerHandle", s_GetTraceLoggerHandle),
    E("GetTraceEnableFlags", s_GetTraceEnable2), E("GetTraceEnableLevel", s_GetTraceEnable2),
    E("EventRegister", s_EventRegister), E("EventUnregister", s_EventUnregister),
    E("EventWrite", s_EventWrite), E("EventWriteTransfer", s_EventWriteTransfer), E("EventEnabled", s_EventEnabled),
    E("ProcessPrng", s_ProcessPrng),
    { 0, 0 }
};
