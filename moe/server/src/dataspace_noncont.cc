/*
 * (c) 2008-2009 Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *               Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#include "dataspace_noncont.h"
#include "quota.h"
#include "pages.h"

#include <l4/sys/task.h>
#include <l4/sys/cache.h>

#include <l4/cxx/iostream>
#include <l4/cxx/minmax>
#include <l4/cxx/exceptions>
#include <cstring>
#include <climits>

using cxx::min;

void
Moe::Dataspace_noncont::unmap_page(Page const &p, bool ro) const noexcept
{
  if (p.valid())
    l4_task_unmap(L4_BASE_TASK_CAP,
                  l4_fpage(reinterpret_cast<unsigned long>(*p), page_shift(),
                  ro ? L4_FPAGE_W : L4_FPAGE_RWX), L4_FP_OTHER_SPACES);
}

void
Moe::Dataspace_noncont::free_page(Page &p) const noexcept
{
  unmap_page(p);
  if (p.valid() && !Moe::Pages::unshare(*p))
    {
      //L4::cout << "free page @" << *p << '\n';
      qalloc()->free_pages(*p, page_size());
    }

  p.set(0, 0);
}

Moe::Dataspace::Address
Moe::Dataspace_noncont::map_address(l4_addr_t offset, Flags flags) const
{
  if (!check_limit(offset))
    return Address(-L4_ERANGE);

  Page &p = alloc_page(offset);

  flags &= map_flags();

  if (flags.w() && (p.flags() & Page_cow))
    {
      if (Moe::Pages::ref_count(*p) == 1)
        p.set(*p, p.flags() & ~Page_cow);
      else
        {
          void *np = qalloc()->alloc_pages(page_size(), page_size(), cfg());
          Moe::Pages::share(np);

          // L4::cout << "copy on write for " << *p << " to " << np << '\n';
          memcpy(np, *p, page_size());
          // FIXME: we should pass information if this page is to be mapped
          // executable or not and conditionally make I caches coherent.
          // And we should provide a single API with opcode bits to allow
          // a combination of cache clean and I cache coherency in a single
          // operation.
          l4_cache_coherent(reinterpret_cast<l4_addr_t>(np),
                            reinterpret_cast<l4_addr_t>(np) + page_size());
          l4_cache_clean_data(reinterpret_cast<l4_addr_t>(np),
                              reinterpret_cast<l4_addr_t>(np) + page_size());
          unmap_page(p);
          Moe::Pages::unshare(*p);
          p.set(np, 0);
        }
    }

  if (!*p)
    {
      p.set(qalloc()->alloc_pages(page_size(), page_size(), cfg()), 0);
      Moe::Pages::share(*p);
      memset(*p, 0, page_size());
      // No need for I cache coherence, as we just zero fill and assume that
      // this is no executable code
      l4_cache_clean_data(reinterpret_cast<l4_addr_t>(*p),
                          reinterpret_cast<l4_addr_t>(*p) + page_size());
    }

  return Address(l4_addr_t(*p), page_shift(), flags, offset & (page_size()-1));
}

Moe::Dataspace::Address
Moe::Dataspace_noncont::address(l4_addr_t offset, Flags flags,
                                l4_addr_t hot_spot, l4_addr_t min,
                                l4_addr_t max) const
{
  Address a = map_address(offset, flags);
  if (a.is_nil() || page_shift() == L4_PAGESHIFT)
    return a;

  l4_addr_t const diff = offset ^ hot_spot;
  min = l4_trunc_page(min);

  /*
   * A page larger than L4_PAGESIZE is mapped only as far as it fits into the
   * target window [min, max] at the same position relative to the hot spot.
   * The page is physically contiguous, so any aligned part of it can be
   * mapped.
   */
  unsigned char order = page_shift();
  for (; order > L4_PAGESHIFT; --order)
    {
      // Do offset and hot_spot have the same position within the flexpage?
      l4_addr_t mask = (1UL << order) - 1;
      if (diff & mask)
        continue;

      // Does the target flexpage around hot_spot stay within [min, max]?
      l4_addr_t base = l4_trunc_size(hot_spot, order);
      if (base < min || base + mask > max)
        continue;

      break;
    }

  l4_addr_t in_page = offset & (page_size() - 1);
  return Address(a.bs() + l4_trunc_size(in_page, order), order,
                 flags & map_flags(), in_page & ((1UL << order) - 1));
}

l4_ret_t
Moe::Dataspace_noncont::copy_address(l4_addr_t offset, Flags flags,
                                     l4_addr_t *addr, unsigned long *size) const
{
  auto a = map_address(offset, flags);
  if (a.is_nil())
    return -L4_ERANGE;

  *addr = reinterpret_cast<l4_addr_t>(a.adr());
  *size = a.sz() - a.of();
  return 0;
}

l4_ret_t
Moe::Dataspace_noncont::pre_allocate(L4Re::Dataspace::Offset offset,
                                     L4Re::Dataspace::Size size,
                                     unsigned rights)
{
  if (!check_range(offset, size))
    return -L4_ERANGE;

  l4_addr_t end_off = l4_round_size(offset + size, page_shift());

  l4_size_t ps = page_size();
  for (l4_addr_t o = l4_trunc_size(offset, page_shift()); o < end_off; o += ps)
    {
      Address a = address(o, map_flags(rights));
      if (a.is_nil())
        return a.error();
    }
  return 0;
}

l4_ret_t
Moe::Dataspace_noncont::clear(L4Re::Dataspace::Offset offs,
                              L4Re::Dataspace::Size size) const
{
  if (!check_limit(offs))
    return -L4_ERANGE;

  unsigned long sz = min(size, round_size()-offs);
  unsigned long pg_sz = page_size();
  unsigned long pre_sz = offs & (pg_sz-1);
  if (pre_sz)
    {
      pre_sz = min(pg_sz - pre_sz, sz);
      Moe::Dataspace::clear(offs, pre_sz);
      sz -= pre_sz;
      offs += pre_sz;
    }

  unsigned long u_sz = sz & ~(pg_sz-1);

  while (u_sz)
    {
      // printf("ds free page offs %lx\n", offs);
      free_page(page(offs));
      offs += pg_sz;
      u_sz -= pg_sz;
    }

  sz &= (pg_sz-1);

  if (sz)
    Moe::Dataspace::clear(offs, sz);

  return 0;
}

namespace {
  class Mem_one_page : public Moe::Dataspace_noncont
  {
  public:
    Mem_one_page(unsigned long size, Flags flags,
                 Single_page_alloc_base::Config cfg,
                 unsigned char page_shift) noexcept
    : Moe::Dataspace_noncont(size, cfg, flags, page_shift)
    {}

    ~Mem_one_page() noexcept
    { free_page(page(0)); }

    Page &page(unsigned long /*offs*/) const noexcept override
    { return const_cast<Page &>(_page); }

    Page &alloc_page(unsigned long /*offs*/) const noexcept override
    { return const_cast<Page &>(_page); }
  };

  class Mem_small : public Moe::Dataspace_noncont
  {
    enum
    {
      Meta_align_bits = 10,
      Meta_align      = 1UL << Meta_align_bits,
    };

  public:
    unsigned long meta_size() const noexcept
    { return (l4_round_size(num_pages()*sizeof(unsigned long), Meta_align_bits)); }
    Mem_small(unsigned long size, Flags flags,
              Single_page_alloc_base::Config cfg, unsigned char page_shift)
    : Moe::Dataspace_noncont(size, cfg, flags, page_shift)
    {
      void *p = qalloc()->alloc_pages(meta_size(), Meta_align, cfg);
      memset(p, 0, meta_size());
      _pages = static_cast<Page *>(p);
    }

    ~Mem_small() noexcept
    {
      for (unsigned long i = num_pages(); i > 0; --i)
        free_page(page((i - 1) << page_shift()));

      qalloc()->free_pages(_pages, meta_size());
    }

    Page &page(unsigned long offs) const noexcept override
    { return _pages[offs >> page_shift()]; }

    Page &alloc_page(unsigned long offs) const noexcept override
    { return _pages[offs >> page_shift()]; }

  };

  class Mem_big : public Moe::Dataspace_noncont
  {
  public:

    // use a 4KiB second level for page management
    static unsigned long meta2_size() noexcept
    { return 1UL << 12; }

    static unsigned long entries2() noexcept
    { return meta2_size() / sizeof(Page *); }

  private:
    class L1
    {
    private:
      unsigned long p;

    public:
      Page *l2() const noexcept { return reinterpret_cast<Page*>(p & ~0xfffUL); }

      Page &operator [] (unsigned idx) noexcept
      { return l2()[idx]; }
      Page *operator * () const noexcept { return l2(); }
      unsigned long cnt() const noexcept { return p & 0xfffUL; }
      void inc() noexcept { p = (p & ~0xfffUL) | (((p & 0xfffUL)+1) & 0xfffUL); }
      void dec() noexcept { p = (p & ~0xfffUL) | (((p & 0xfffUL)-1) & 0xfffUL); }
      void set(void* _p) noexcept { p = reinterpret_cast<unsigned long>(_p); }
    };

    L1 &__p(unsigned long offs) const noexcept
    {
      return reinterpret_cast<L1*>(_pages)[(offs >> page_shift()) / entries2()];
    }

    unsigned l2_idx(unsigned long offs) const
    { return (offs >> page_shift()) & (entries2() - 1); }

  public:
    unsigned long entries1() const noexcept
    { return (num_pages() + entries2() - 1) / entries2(); }

    long meta1_size() const noexcept
    { return l4_round_size(entries1() * sizeof(L1 *), 10); }

    Mem_big(unsigned long size, Flags flags,
            Single_page_alloc_base::Config cfg, unsigned char page_shift)
    : Moe::Dataspace_noncont(size, cfg, flags, page_shift)
    {
      void *p = qalloc()->alloc_pages(meta1_size(), 1024, cfg);
      memset(p, 0, meta1_size());
      _pages = static_cast<Page *>(p);
    }

    ~Mem_big() noexcept
    {
      for (unsigned long i = 0; i < size(); i += page_size())
        free_page(page(i));

      for (L1 *p = reinterpret_cast<L1 *>(_pages);
           p != reinterpret_cast<L1 *>(_pages) + entries1(); ++p)
        {
          if (**p)
            qalloc()->free_pages(**p, meta2_size());
          p->set(0);
        }

      qalloc()->free_pages(_pages, meta1_size());
    }

    Page &page(unsigned long offs) const noexcept override
    {
      static Page invalid_page;
      if (!*__p(offs))
        return invalid_page;

      return __p(offs)[l2_idx(offs)];
    }

    Page &alloc_page(unsigned long offs) const override
    {
      L1 &_p = __p(offs);
      if (!*_p)
        {
          void *a = qalloc()->alloc_pages(meta2_size(), meta2_size(), cfg());
          assert (((l4_addr_t)a & 0xfff) == 0);
          _p.set(a);
          memset(a, 0, meta2_size());
        }

      return _p[l2_idx(offs)];
    }
  };
};


Moe::Dataspace_noncont *
Moe::Dataspace_noncont::create(Moe::Q_alloc *q, unsigned long size,
                               Single_page_alloc_base::Config cfg,
                               Flags flags, unsigned char page_shift)
{
  unsigned long pages = (size + (1UL << page_shift) - 1) >> page_shift;
  if (pages <= 1)
    return q->make_obj<Mem_one_page>(size, flags, cfg, page_shift);
  else if (pages <= L4_PAGESIZE / sizeof(unsigned long))
    return q->make_obj<Mem_small>(size, flags, cfg, page_shift);
  else
    return q->make_obj<Mem_big>(size, flags, cfg, page_shift);
}

