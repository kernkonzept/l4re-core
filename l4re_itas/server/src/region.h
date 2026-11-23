/*
 * (c) 2008-2009 Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *               Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include <stdlib.h>

#include <l4/cxx/bitmap>
#include <l4/cxx/hlist>
#include <l4/cxx/ref_ptr>
#include <l4/re/dataspace>
#include <l4/re/debug>
#include <l4/re/shared_cap>
#include <l4/re/util/region_mapping_svr>
#include <l4/sys/cxx/ipc_epiface>
#include <l4/sys/exception>
#include <l4/sys/types.h>
#include <l4/sys/pf_trampoline.h>
#include <l4/util/thread.h>

#include "debug.h"
#include "ds_cap_ref.h"
#include "ffi.h"
#include "lock.h"

inline void *operator new (size_t s, cxx::Nothrow const &) noexcept { return malloc(s); }
inline void operator delete (void *p, cxx::Nothrow const &) noexcept { return free(p); }

class Page_bitmap : public cxx::Ref_obj, private cxx::Bitmap_base
{
  Page_bitmap(unsigned num_bits) noexcept;

  static void *operator new(l4_size_t sz, unsigned num_bits) noexcept
  {
    sz += bit_buffer_bytes(num_bits);
    return malloc(sz);
  }

public:
  void operator delete(void *ptr)
  { free(ptr); }

  static cxx::Ref_ptr<Page_bitmap> create(unsigned num_bits)
  { return cxx::Ref_ptr<Page_bitmap>(new (num_bits) Page_bitmap(num_bits)); }

  using cxx::Bitmap_base::operator[];
  using cxx::Bitmap_base::bit;
  using cxx::Bitmap_base::atomic_set_bit;
  using cxx::Bitmap_base::atomic_clear_bit;

private:
  char _storage[];  // flexible array member - extension by gcc/clang
};

using Page_bitmap_ptr = cxx::Ref_ptr<Page_bitmap>;

#ifndef CONFIG_MMU
/**
 * Dataspace shared by anonymous allocations; freed pages are reused.
 */
class Anon_pool : public cxx::Ref_obj, public cxx::H_list_item,
                  private cxx::Bitmap_base
{
  Anon_pool(L4Re::Shared_cap<L4Re::Dataspace> const &ds,
            l4_size_t size) noexcept;

  static void *operator new(l4_size_t sz, unsigned pages) noexcept
  { return malloc(sz + bit_buffer_bytes(pages)); }

public:
  /// Size of the first pool
  static constexpr l4_size_t Min_size = 256UL << 10;  // 256 KiB
  /// Maximum size of a pool
  static constexpr l4_size_t Max_size = 64UL << 20;   // 64 MiB

  ~Anon_pool() noexcept;

  void operator delete(void *ptr)
  { free(ptr); }

  static Anon_pool *create(L4Re::Shared_cap<L4Re::Dataspace> const &ds,
                           l4_size_t size) noexcept
  { return new (size >> L4_PAGESHIFT) Anon_pool(ds, size); }

  L4Re::Shared_cap<L4Re::Dataspace> const &ds() const noexcept
  { return _ds; }

  l4_size_t size() const noexcept
  { return _size; }

  l4_ret_t attach() noexcept;
  long alloc(l4_size_t size) noexcept;
  void release(l4_size_t offs, l4_size_t size) noexcept;

private:
  L4Re::Shared_cap<L4Re::Dataspace> _ds;
  l4_size_t _size;
  l4_addr_t _addr = L4_INVALID_ADDR;
  char _storage[];  // flexible array member - extension by gcc/clang
};

using Anon_pool_ptr = cxx::Ref_ptr<Anon_pool>;
#endif

class Region_map;

class Region_handler
{
  L4Re::Rm::Offset _offs = 0;
  l4_size_t _anon_offs = 0;
  Ds_cap_references::Ds_cap_ref _mem;
  L4Re::Shared_cap<L4Re::Dataspace> _anon_mem;
#ifdef CONFIG_MMU
  Page_bitmap_ptr _anon_pages;
#else
  Anon_pool_ptr _anon_pool;
#endif
  l4_cap_idx_t _client_cap = L4_INVALID_CAP;
  L4Re::Rm::Region_flags _flags = L4Re::Rm::Region_flags(0);
  bool _attached = false;

#ifdef CONFIG_MMU
  l4_ret_t map_cow_page(L4Re::Util::Region const &r,
                        L4Re::Dataspace::Flags ds_flags, l4_addr_t addr) const noexcept;
#endif

public:
  typedef l4_umword_t Map_result;
  using Dataspace = Ds_cap_references::Ds_cap_ref;

  Region_handler() noexcept = default;
  Region_handler(Ds_cap_references::Ds_cap_ref mem,
                 l4_cap_idx_t client_cap,
                 L4Re::Rm::Offset offset,
                 L4Re::Rm::Region_flags flags) noexcept
  : _offs(offset), _mem(mem), _client_cap(client_cap), _flags(flags)
  {}

  int init(Region_map *rm, unsigned long size) noexcept;
  void release_anon_mem(unsigned long size) const noexcept;

  L4::Cap<L4Re::Dataspace> memory() const noexcept
  { return _mem.itas_cap(); }

  l4_cap_idx_t client_cap_idx() const noexcept
  { return _client_cap; }

  L4Re::Rm::Offset offset() const noexcept
  { return _offs; }

  L4Re::Rm::Region_flags flags() const noexcept
  { return _flags; }

  Region_handler operator + (l4_int64_t offset) const noexcept
  {
    Region_handler n = *this;
    n._offs += offset;
    n._anon_offs += offset;
    return n;
  }

  void free(l4_addr_t start, unsigned long size) const noexcept;

  l4_ret_t map(l4_addr_t addr, L4Re::Util::Region const &r, bool writable,
               Map_result *result) const noexcept;

  l4_ret_t page_in(L4Re::Util::Region const &r, l4_addr_t start, l4_addr_t end,
                   L4Re::Rm::Region_flags rights, Map_result *result) const noexcept;

  l4_ret_t map_info(l4_addr_t *start_addr, l4_addr_t *end_addr) const noexcept;

  bool attached(l4_addr_t beg, l4_addr_t end) noexcept;
  bool detached(l4_addr_t beg, l4_addr_t end) const noexcept;
};


using Region_map_interface =
  L4::Kobject_3t<void, L4Re::Rm, L4::Exception, L4Re::Debug_obj>;


class Region_map
: public L4Re::Util::Region_map<Region_handler, cxx::New_allocator>,
  public L4Re::Util::Rm_server<Region_map, Dbg>
{
private:
  typedef L4Re::Util::Region_map<Region_handler, cxx::New_allocator> Base;

#ifdef CONFIG_MMU
  /// Size of pool for anonymous memory allocations
  static constexpr l4_size_t Ds_pool_size = 256UL << 20;  // 256 MiB

  /// Threshold above which a dedicated dataspace is always allocated
  static constexpr l4_size_t Ds_threshold = 32UL << 20;   // 32 MiB
#else
  /// Threshold above which a dedicated dataspace is always allocated
  static constexpr l4_size_t Ds_threshold = Anon_pool::Max_size;
#endif

public:
  using Dataspace = Ds_cap_references::Ds_cap_ref;
  enum { Have_find = true };

  l4_ret_t validate_ds(L4::Ipc::Snd_fpage const &ds_cap,
                              L4Re::Rm::Region_flags,
                              Ds_cap_references::Ds_cap_ref *ds)
  {
    if (!ds_cap.local_id_received())
      return -L4_ENOENT;

    // We received a local capability index, get it with cap.base(). Get an
    // ITAS holding reference to the cap slot so that the underlying capapility
    // does not vanish until the region is detached.
    Ds_cap_references::Ds_cap_ref ref = _ds_cap_refs.lookup(ds_cap.base());
    if (!ref)
      return -L4_ENOMEM;

    *ds = cxx::move(ref);
    return L4_EOK;
  }

  Region_map();
  virtual ~Region_map() {}

  void *attach(void *addr, unsigned long size, Region_handler const &hdlr,
               L4Re::Rm::Flags attach_flags = L4Re::Rm::Flags(0),
               unsigned char align = L4_PAGESHIFT,
               char const *name = nullptr, unsigned name_len = 0,
               L4Re::Rm::Offset backing_offset = 0) noexcept;

  void init();

  void debug_dump(unsigned long function) const;
  l4_ret_t page_in(l4_addr_t min_addr, l4_addr_t max_addr,
                   L4Re::Rm::Region_flags rights);

  struct Anon_alloc
  {
    L4Re::Shared_cap<L4Re::Dataspace> ds;
    Page_bitmap_ptr page_bm;
    l4_size_t offs;
#ifndef CONFIG_MMU
    Anon_pool_ptr pool = Anon_pool_ptr();
#endif
  };

  cxx::Result<Anon_alloc> alloc_anon_mem(l4_size_t size, bool pooled = true);

private:
  struct Ds_alloc
  {
    L4Re::Shared_cap<L4Re::Dataspace> ds;
    Page_bitmap_ptr page_bm;
  };

  cxx::Result<Ds_alloc> alloc_ds(l4_size_t size);
#ifndef CONFIG_MMU
  cxx::Result<Anon_pool *> create_anon_pool(l4_size_t size);
#endif

  Ds_cap_references _ds_cap_refs;
#ifdef CONFIG_MMU
  L4Re::Shared_cap<L4Re::Dataspace> _anon_mem;
  Page_bitmap_ptr _anon_page_bm;
  l4_addr_t _anon_offset = 0;
#else
  cxx::H_list<Anon_pool> _anon_pools;
  Anon_pool_ptr _anon_pool_cache;
#endif
};

class Region_map_svr
: public L4::Epiface_t<Region_map_svr, Region_map_interface>
{
public:
  class Read_access
  {
    Region_map const &_rm;
    Rw_lock_read_scope _read_scope;

  public:
    explicit Read_access(Region_map const &rm, Rw_lock &lock)
    : _rm(rm), _read_scope(lock)
    {}

    Region_map const *operator->() const { return &_rm; }
  };

  void init() { _region_map.init(); }
  void init_cow();

  bool add_area(l4_addr_t start, l4_addr_t end,
                L4Re::Rm::F::Region_flags region_flags)
  { return _region_map.add_area(L4Re::Util::Region(start, end), region_flags); }

  bool add_region(l4_addr_t start, l4_addr_t end, L4::Cap<L4Re::Dataspace> mem,
                  L4Re::Rm::F::Region_flags region_flags, char const *name,
                  unsigned name_len, L4Re::Rm::Offset backing_offset)
  {
    L4Re::Util::Region region(start, end, name, name_len, backing_offset);
    Region_handler handler(Ds_cap_references::Ds_cap_ref(mem), mem.cap(), 0,
                           region_flags);
    if (int err = handler.init(&_region_map, end - start + 1); err < 0)
      return false;
    if (!_region_map.add_region(region, handler))
      {
        handler.release_anon_mem(end - start + 1);
        return false;
      }
    return true;
  }

  l4_addr_t attach_area(l4_addr_t addr, unsigned long size,
                   L4Re::Rm::Flags flags = L4Re::Rm::Flags(0)) noexcept
  {
    Rw_lock_write_scope scope(_lock);
    return _region_map.attach_area(addr, size, flags);
  }

  bool detach_area(l4_addr_t addr) noexcept
  {
    Rw_lock_write_scope scope(_lock);
    return _region_map.detach_area(addr);
  }

  void *attach(void *addr, l4_size_t size, L4::Cap<L4Re::Dataspace> mem,
               L4Re::Rm::Flags flags, char align = L4_PAGESHIFT,
               char const *name = nullptr, unsigned name_len = 0,
               L4Re::Rm::Offset backing_offset = 0)
  {
    Rw_lock_write_scope scope(_lock);

    Region_handler handler(Ds_cap_references::Ds_cap_ref(mem), mem.cap(), 0,
                           flags.region_flags());
    if (handler.init(&_region_map, size) < 0)
      return L4_INVALID_PTR;

    return _region_map.attach(addr, size, handler, flags.attach_flags(), align,
                              name, name_len, backing_offset);
  }

  Read_access read_access() const
  { return Read_access(_region_map, _lock); }

  l4_ret_t add_rescue_jump(l4_addr_t pc_begin, l4_addr_t pc_end,
                           l4_addr_t rescue_pc)
  {
    // No locking necessary. Always accessed from ITAS main thread.
    return _region_map.add_rescue_jump(pc_begin, pc_end, rescue_pc);
  }

  l4_addr_t find_rescue_jump(l4_addr_t pc) const noexcept
  {
    // No locking necessary. Always accessed from ITAS main thread.
    return _region_map.find_rescue_jump(pc);
  }

  L4UTIL_THREAD_CXX_FUNC_PROTO(thread_pf_handler,
                               l4_pf_trampoline_t *tramp, l4_addr_t addr);

  // L4Re::Rm API

  long op_attach(L4Re::Rm::Rights rights, l4_addr_t &start,
                 unsigned long size, L4Re::Rm::Flags flags,
                 L4::Ipc::Snd_fpage ds_cap, L4Re::Rm::Offset offs,
                 unsigned char align, l4_cap_idx_t client_cap_idx,
                 L4::Ipc::String<> name, L4Re::Rm::Offset backing_offset)
  {
    Rw_lock_write_scope scope(_lock);
    return _region_map.op_attach(rights, start, size, flags, ds_cap, offs,
                                 align, client_cap_idx, name, backing_offset);
  }

  long op_free_area(L4Re::Rm::Rights rights, l4_addr_t start)
  {
    Rw_lock_write_scope scope(_lock);
    return _region_map.op_free_area(rights, start);
  }

  long op_find(L4Re::Rm::Rights rights, l4_addr_t &addr, unsigned long &size,
               L4Re::Rm::Flags &flags, L4Re::Rm::Offset &offset,
               l4_cap_idx_t &m)
  {
    Rw_lock_read_scope scope(_lock);
    return _region_map.op_find(rights, addr, size, flags, offset, m);
  }

  long op_detach(L4Re::Rm::Rights rights, l4_addr_t addr,
                 unsigned long size, unsigned flags,
                 l4_addr_t &start, l4_addr_t &rsize,
                 l4_cap_idx_t &mem_cap)
  {
    Rw_lock_write_scope scope(_lock);
    return _region_map.op_detach(rights, addr, size, flags, start, rsize,
                                 mem_cap);
  }

  long op_reserve_area(L4Re::Rm::Rights rights, l4_addr_t &start,
                       unsigned long size, L4Re::Rm::Flags flags,
                       unsigned char align)
  {
    Rw_lock_write_scope scope(_lock);
    return _region_map.op_reserve_area(rights, start, size, flags, align);
  }

  long op_get_regions(L4Re::Rm::Rights rights, l4_addr_t addr,
                      L4::Ipc::Array_ref<L4Re::Rm::Region> &regions)
  {
    Rw_lock_read_scope scope(_lock);
    return _region_map.op_get_regions(rights, addr, regions);
  }

  long op_get_areas(L4Re::Rm::Rights rights, l4_addr_t addr,
                    L4::Ipc::Array_ref<L4Re::Rm::Area> &areas)
  {
    Rw_lock_read_scope scope(_lock);
    return _region_map.op_get_areas(rights, addr, areas);
  }

  long op_get_info(L4Re::Rm::Rights rights, l4_addr_t addr,
                   L4::Ipc::String<char> &name,
                   L4Re::Rm::Offset &backing_offset)
  {
    Rw_lock_read_scope scope(_lock);
    return _region_map.op_get_info(rights, addr, name, backing_offset);
  }

  l4_ret_t op_add_rescue_jump(L4Re::Rm::Rights rights, l4_addr_t pc_begin,
                              l4_addr_t pc_end, l4_addr_t rescue_pc)
  {
    // No locking necessary. Always accessed from ITAS main thread.
    return _region_map.op_add_rescue_jump(rights, pc_begin, pc_end, rescue_pc);
  }

  l4_ret_t op_remove_rescue_jump(L4Re::Rm::Rights rights, l4_addr_t pc)
  {
    // No locking necessary. Always accessed from ITAS main thread.
    return _region_map.op_remove_rescue_jump(rights, pc);
  }

  l4_ret_t op_page_in(L4Re::Rm::Rights, l4_addr_t, l4_addr_t,
                      L4Re::Rm::Region_flags, L4::Ipc::Snd_fpage &,
                      L4Re::Rm::page_in_fn &helper)
  {
    helper = &thread_page_in_handler;
    return L4_EOK;
  }

  // L4::Pager API

  l4_ret_t op_page_fault(L4::Pager::Rights rights, l4_umword_t addr,
                         l4_umword_t pc, L4::Ipc::Opt<L4::Ipc::Snd_fpage> &fp)
  {
    Rw_lock_read_scope scope(_lock);
    return _region_map.op_page_fault(rights, addr, pc, fp);
  }

  l4_ret_t op_io_page_fault(L4::Io_pager::Rights,
                            l4_fpage_t io_pfa, l4_umword_t pc,
                            L4::Ipc::Opt<L4::Ipc::Snd_fpage> &);

  // L4::Exception API

  l4_ret_t op_exception(L4::Exception::Rights, l4_exc_regs_t &regs,
                        L4::Ipc::Opt<L4::Ipc::Snd_fpage> &fp);

  // L4Re::Debug_obj API

  l4_ret_t op_debug(L4Re::Debug_obj::Rights, unsigned long function)
  {
    Rw_lock_read_scope scope(_lock);
    _region_map.debug_dump(function);
    return 0;
  }

  l4_ret_t page_in(l4_addr_t min_addr, l4_addr_t max_addr,
                   L4Re::Rm::Region_flags rights);

private:
  FFI_DECLARE_CLASS_FN(l4_ret_t, thread_page_in_handler,
                       l4_addr_t min_addr, l4_addr_t max_addr,
                       L4Re::Rm::Region_flags rights);

  Region_map _region_map;
  mutable Rw_lock _lock;
};


