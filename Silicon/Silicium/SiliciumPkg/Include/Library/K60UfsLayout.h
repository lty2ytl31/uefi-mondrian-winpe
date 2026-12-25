// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared by the Windows Storport miniport and both read-only UEFI paths.
// All offsets here are 4096-byte logical blocks, never 512-byte sectors.
#ifndef K60_UFS_LAYOUT_H
#define K60_UFS_LAYOUT_H

#define K60_BLOCK          4096u
#define K60_LU_BLOCKS      124212224u
#define K60_USER           3115520u
#define K60_LAST           124212216u
#define K60_BOOT_BLOCKS    (320u * 256u)
#define K60_WINDOW         (K60_USER + K60_BOOT_BLOCKS + 256u)
#define K60_NTFS           256u
#define K60_NTFS_BLOCKS    (16u * 262144u)
#define K60_DISK_BLOCKS    (K60_NTFS + K60_NTFS_BLOCKS + 256u)
// V2 is provisioned offline. ESP and Windows are writable, all metadata
// including the MSR and both GPT copies stays immutable to Windows.
#define K60_ESP_END        (K60_BOOT_BLOCKS - 256u)
#define K60_MSR_BLOCKS     (16u * 256u)
#define K60_V2_NTFS        (K60_ESP_END + K60_MSR_BLOCKS)
#define K60_V2_COUNT       (128u * 262144u)
#define K60_V2_BLOCKS      (K60_V2_NTFS + K60_V2_COUNT + 256u)
#define K60_LARGE_COUNT    (461u * 262144u)
#define K60_LARGE_BLOCKS   (K60_V2_NTFS + K60_LARGE_COUNT + 256u)
#if K60_WINDOW + K60_LARGE_BLOCKS > K60_LAST + 1
#error K60 v2 disk exceeds userdata
#endif
#define K60_PROBE_BYTES    (10u * K60_BLOCK)
#if K60_WINDOW + K60_DISK_BLOCKS > K60_LAST + 1
#error K60 disk exceeds userdata
#endif

typedef unsigned char k60_byte;
typedef unsigned int k60_u32;
typedef unsigned long long k60_u64;
typedef int (*k60_reader)(void *, k60_u32, k60_u32, k60_byte *);

static inline k60_u32 k60_le32(const k60_byte *p)
{
  return p[0] | (p[1] << 8) | (p[2] << 16) | ((k60_u32)p[3] << 24);
}

static inline k60_u64 k60_le64(const k60_byte *p)
{
  return k60_le32(p) | ((k60_u64)k60_le32(p+4) << 32);
}

static inline int k60_equal(const k60_byte *a, const k60_byte *b, k60_u32 n)
{
  while (n--) {
    if (*a++ != *b++) return 0;
  }
  return 1;
}

static inline int k60_zero(const k60_byte *a, k60_u32 n)
{
  while (n--) {
    if (*a++) return 0;
  }
  return 1;
}

static inline k60_u32 k60_crc(const k60_byte *p, k60_u32 n)
{
  k60_u32 crc = ~0u;
  while (n--) {
    crc ^= *p++;
    for (unsigned bit = 0; bit < 8; bit++)
      crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
  }
  return ~crc;
}

// Reject arithmetic overflow before converting a guest LBA to the physical
// LUN. No request can change the MBR, GPT, hidden boot area, or Android tail.
static inline int k60_translate(k60_u64 start, k60_u32 count, int write,
                                k60_u32 *physical)
{
  k60_u32 limit = write ? K60_NTFS + K60_NTFS_BLOCKS : K60_DISK_BLOCKS;
  if (!physical || !count || start >= limit || count > limit - start ||
      (write && start < K60_NTFS)) return 0;
  *physical = K60_WINDOW + (k60_u32)start;
  return 1;
}

// Internal selectors only. Both system layouts use the K60UFS02 seal.
enum { K60_DATA = 1, K60_SYSTEM128 = 2, K60_SYSTEM461 = 3 };
static inline k60_u32 k60_blocks(unsigned profile)
{
  switch (profile) {
  case K60_DATA: return K60_DISK_BLOCKS;
  case K60_SYSTEM128: return K60_V2_BLOCKS;
  case K60_SYSTEM461: return K60_LARGE_BLOCKS;
  default: return 0;
  }
}
static inline int k60_system_last(k60_u64 last)
{
  return last == K60_V2_BLOCKS-1 || last == K60_LARGE_BLOCKS-1;
}

static inline int k60_map(unsigned version, k60_u64 start, k60_u32 count,
                          int write, k60_u32 *physical)
{
  if (version == 1) return k60_translate(start,count,write,physical);
  k60_u32 disk = k60_blocks(version);
  if (!physical || !count || start >= disk || count > disk-start) return 0;
  if (write && !((start >= 256 && start+count <= K60_ESP_END) ||
                 (start >= K60_V2_NTFS && start+count <= disk-256u))) return 0;
  *physical = K60_WINDOW + (k60_u32)start;
  return 1;
}

static const k60_byte k60_disk_guid[16] = {
  0xfd,0xcd,0x7f,0x3b,0xfc,0x83,0x71,0x40,0xb4,0x7f,0xd6,0xc0,0x6b,0xa6,0x52,0xb4
};
static const k60_byte k60_ntfs_guid[16] = {
  0xd1,0x54,0x6c,0xea,0x65,0x4c,0x62,0x42,0xa6,0xb4,0xed,0x59,0xcf,0xe4,0x07,0x90
};
static const k60_byte k60_boot_guid[16] = {
  0xcc,0x9e,0xaf,0x6d,0x47,0x32,0xd6,0x49,0x93,0x5c,0x30,0x15,0x21,0x60,0x17,0x74
};
static const k60_byte k60_esp_guid[16] = {
  0x6c,0x7a,0xc4,0x42,0x38,0x0d,0x23,0x4a,0x97,0x87,0x6b,0x33,0x8a,0xb7,0xe5,0x38
};

static inline int k60_gpt_header(k60_byte *h, k60_u32 self, k60_u32 peer,
                                 k60_u32 first, k60_u32 last, k60_u32 table,
                                 k60_u32 entries)
{
  k60_u32 expected = k60_le32(h+16);
  // Only the private copy in the caller's scratch space is modified.
  for (unsigned i = 16; i < 20; i++) h[i] = 0;
  return k60_equal(h, (const k60_byte *)"EFI PART", 8) &&
         k60_le32(h+8) == 0x10000 && k60_le32(h+12) == 92 &&
         k60_le32(h+20) == 0 && k60_crc(h,92) == expected &&
         k60_le64(h+24) == self && k60_le64(h+32) == peer &&
         k60_le64(h+40) == first && k60_le64(h+48) == last &&
         !k60_zero(h+56,16) && k60_le64(h+72) == table &&
         k60_le32(h+80) == entries && k60_le32(h+84) == 128;
}

static inline int k60_name(const k60_byte *e)
{
  static const k60_byte name[] = {'u',0,'s',0,'e',0,'r',0,'d',0,'a',0,'t',0,'a',0,0,0};
  return k60_equal(e+56,name,sizeof(name));
}

// The K60 uses 64 entries with an unusual gap before the secondary header.
// Validate both copies byte-for-byte. No address read from the disk controls
// a raw read or changes the allowed write window.
static inline int k60_gpt(void *ctx, k60_reader read_blocks, k60_byte *tmp,
                          int inner, k60_u32 system_blocks)
{
  static const k60_byte android[16] = {
    0xe6,0xe7,0x81,0x1b,0x0d,0xf5,0x9b,0x41,0xa7,0x39,0x2a,0xee,0xf8,0xda,0x33,0x35
  };
  static const k60_byte msdata[16] = {
    0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7
  };
  static const k60_byte esp[16] = {
    0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b
  };
  static const k60_byte boot_name[] = {'K',0,'6',0,'0',0,'B',0,'O',0,'O',0,'T',0,0,0};
  static const k60_byte msr[16] = {
    0x16,0xe3,0xc9,0xe3,0x5c,0x0b,0xb8,0x4d,0x81,0x7d,0xf9,0x2d,0xf0,0x02,0x15,0xae
  };
  static const k60_byte msr_id[16] = {
    0x87,0x52,0x41,0x69,0x43,0x7d,0xd2,0x40,0x83,0x4e,0x65,0x58,0xb9,0x1f,0x70,0x43
  };
  int boot = inner == 2, system = inner == 3;
  k60_u32 base = boot ? K60_USER : inner ? K60_WINDOW : 0;
  k60_u32 end = (system ? system_blocks : boot ? K60_BOOT_BLOCKS : inner ? K60_DISK_BLOCKS : K60_LU_BLOCKS)-1;
  k60_u32 last = inner ? end - 5 : K60_LAST;
  k60_u32 blocks = inner ? 4 : 2;
  k60_byte *other = tmp + K60_BLOCK;
  k60_byte *a = tmp + 2 * K60_BLOCK;
  k60_byte *b = tmp + 6 * K60_BLOCK;
  k60_u32 used = 0, match = 0;
  if (!read_blocks(ctx,base+1,1,tmp) ||
      !read_blocks(ctx,base+end,1,other) ||
      !k60_gpt_header(tmp,1,end,6,last,2,blocks*32) ||
      !k60_gpt_header(other,end,1,6,last,last+1,blocks*32) ||
      !k60_equal(tmp+56,other+56,16) ||
      (inner && !k60_equal(tmp+56,boot ? k60_boot_guid : k60_disk_guid,16)) ||
      !read_blocks(ctx,base+2,blocks,a) ||
      !read_blocks(ctx,base+last+1,blocks,b) ||
      !k60_equal(a,b,blocks*K60_BLOCK) ||
      k60_le32(tmp+88) != k60_le32(other+88) ||
      k60_le32(tmp+88) != k60_crc(a,blocks*K60_BLOCK)) return 0;
  for (k60_u32 i = 0; i < blocks*32; i++) {
    k60_byte *e = a + 128*i;
    if (k60_zero(e,16)) {
      if (inner && !k60_zero(e,128)) return 0;
      continue;
    }
    k60_u64 lo = k60_le64(e+32), hi = k60_le64(e+40);
    if (k60_zero(e+16,16) || lo < 6 || hi < lo || hi > last) return 0;
    for (k60_u32 j = 0; j < i; j++) {
      k60_byte *prev = a + 128*j;
      if (k60_zero(prev,16)) continue;
      if (k60_equal(prev+16,e+16,16) ||
          (lo <= k60_le64(prev+40) && hi >= k60_le64(prev+32))) return 0;
    }
    used++;
    if (system) {
      if (i > 2 || k60_le64(e+48) ||
          !k60_equal(e,i == 0 ? esp : i == 1 ? msr : msdata,16) ||
          !k60_equal(e+16,i == 0 ? k60_esp_guid : i == 1 ? msr_id : k60_ntfs_guid,16) ||
          lo != (i == 0 ? 256u : i == 1 ? K60_ESP_END : K60_V2_NTFS) ||
          hi+1 != (i == 0 ? K60_ESP_END : i == 1 ? K60_V2_NTFS : system_blocks-256u) ||
          (!i && !k60_equal(e+56,boot_name,sizeof(boot_name)))) return 0;
      match++;
    } else if (boot) {
      if (i || lo != 256 || hi != K60_BOOT_BLOCKS-257 ||
          !k60_equal(e,esp,16) || !k60_equal(e+16,k60_esp_guid,16) ||
          k60_le64(e+48) || !k60_equal(e+56,boot_name,sizeof(boot_name))) return 0;
      match++;
    } else if (k60_name(e)) {
      match++;
      if (inner) {
        if (i || lo != K60_NTFS || hi != K60_NTFS + K60_NTFS_BLOCKS - 1 ||
            !k60_equal(e,msdata,16) || !k60_equal(e+16,k60_ntfs_guid,16) ||
            k60_le64(e+48) != 0) return 0;
      } else if (lo != K60_USER || hi != K60_LAST || !k60_equal(e,android,16)) {
        return 0;
      }
    }
  }
  if (system) return match == 3 && used == 3;
  return match == 1 && used == (inner ? 1u : 37u);
}

enum k60_probe_error {
  K60_VALID, K60_BAD_CAPACITY, K60_BAD_OUTER, K60_BAD_SEAL, K60_BAD_MBR,
  K60_BAD_INNER, K60_BAD_NTFS, K60_BAD_BOOT
};

// Require the exact versioned offline layout, including a clean protective
// MBR and NTFS BPB. The seal detects a missing/incomplete layout, not forgery.
static inline int k60_detect(void *ctx, k60_reader read_blocks, k60_byte *t,
                               k60_u64 blocks, k60_u32 size, unsigned *version)
{
  *version = 0;
  if (!read_blocks || !t || blocks != K60_LU_BLOCKS || size != K60_BLOCK)
    return K60_BAD_CAPACITY;
  if (!k60_gpt(ctx,read_blocks,t,0,0)) return K60_BAD_OUTER;
  if (!read_blocks(ctx,K60_WINDOW-1,1,t)) return K60_BAD_SEAL;
  int v2 = k60_equal(t,(const k60_byte *)"K60UFS02",8);
  unsigned profile = K60_DATA;
  if (v2) {
    switch (k60_le32(t+24)) {
    case K60_V2_COUNT: profile = K60_SYSTEM128; break;
    case K60_LARGE_COUNT: profile = K60_SYSTEM461; break;
    default: return K60_BAD_SEAL;
    }
  }
  k60_u32 disk = k60_blocks(profile);
  k60_u32 ntfs = v2 ? K60_V2_NTFS : K60_NTFS;
  k60_u32 count = v2 ? disk-K60_V2_NTFS-256u : K60_NTFS_BLOCKS;
  if ((!v2 && !k60_equal(t,(const k60_byte *)"K60UFS01",8)) ||
      k60_le32(t+8) != K60_USER || k60_le32(t+12) != K60_WINDOW ||
      k60_le32(t+16) != disk || k60_le32(t+20) != ntfs ||
      k60_le32(t+24) != count ||
      !k60_equal(t+28,k60_disk_guid,16) || !k60_equal(t+44,k60_ntfs_guid,16) ||
      k60_le32(t+60) != k60_crc(t,60)) return K60_BAD_SEAL;
  if (!read_blocks(ctx,K60_WINDOW,1,t) || t[446] != 0 || t[450] != 0xee ||
      k60_le32(t+454) != 1 || k60_le32(t+458) != disk - 1 ||
      !k60_zero(t+462,48) || t[510] != 0x55 || t[511] != 0xaa) return K60_BAD_MBR;
  if (!k60_gpt(ctx,read_blocks,t,v2 ? 3 : 1,disk)) return K60_BAD_INNER;
  if (!read_blocks(ctx,K60_WINDOW+ntfs,1,t) ||
      !k60_equal(t+3,(const k60_byte *)"NTFS    ",8) ||
      t[11] != 0 || t[12] != 16 || t[13] != 1 ||
      k60_le64(t+40) != count-1 ||
      t[510] != 0x55 || t[511] != 0xaa) return K60_BAD_NTFS;
  if ((!v2 && !k60_gpt(ctx,read_blocks,t,2,0)) ||
      !read_blocks(ctx,(v2 ? K60_WINDOW : K60_USER)+256,1,t) || t[11] || t[12] != 16 ||
      k60_le32(t+32) != K60_BOOT_BLOCKS-512 ||
      !k60_equal(t+82,(const k60_byte *)"FAT32   ",8) ||
      t[510] != 0x55 || t[511] != 0xaa) return K60_BAD_BOOT;
  *version = profile;
  return K60_VALID;
}

static inline int k60_validate(void *ctx, k60_reader read_blocks, k60_byte *t,
                               k60_u64 blocks, k60_u32 size)
{
  unsigned version;
  return k60_detect(ctx,read_blocks,t,blocks,size,&version);
}

#endif
