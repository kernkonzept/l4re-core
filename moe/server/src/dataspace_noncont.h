/*
 * (c) 2008-2009 Adam Lackorzynski <adam@os.inf.tu-dresden.de>,
 *               Alexander Warg <warg@os.inf.tu-dresden.de>
 *     economic rights: Technische Universität Dresden (Germany)
 *
 * License: see LICENSE.spdx (in this directory or the directories above)
 */
#pragma once

#include "dataspace.h"

namespace Moe {

/**
 * Dataspace with dynamic backing of physical memory.
 *
 * The dataspace is created in an empty state. Memory pages are allocated
 * and freed dynamically as they are requested by the client.
 */
class Dataspace_noncont : public Dataspace
{
public:
  enum
  {
    Page_addr_mask = ~((1UL << 12)-1),
    Page_cow = 0x04UL,
  };

  class Page
  {
  private:
    unsigned long p;

  public:
    Page() noexcept : p(0) {}
    void *operator * () const noexcept
    { return reinterpret_cast<void*>(p & Page_addr_mask); }
    bool valid() const noexcept { return p & Page_addr_mask;}
    unsigned long flags() const noexcept { return p & ~Page_addr_mask; }

    void set(void *addr, unsigned long flags) noexcept
    {
      p = (reinterpret_cast<unsigned long>(addr) & Page_addr_mask)
          | (flags & ~Page_addr_mask);
    }

    void flags(unsigned long add, unsigned long del = 0) noexcept
    {
      p = (p & Page_addr_mask & ~(del & ~Page_addr_mask))
          | (add & ~Page_addr_mask);
    }

    void addr(void *a) noexcept
    {
      p = (p & ~Page_addr_mask)
          | (reinterpret_cast<unsigned long>(a) & Page_addr_mask);
    }
  };

  bool is_static() const noexcept override { return false; }

  Dataspace_noncont(unsigned long size, Single_page_alloc_base::Config cfg,
                    Flags flags = L4Re::Dataspace::F::RWX,
                    unsigned char page_shift = L4_PAGESHIFT) noexcept
  : Dataspace(size, flags | Flags(Cow_enabled), page_shift),
    _pages(0), _cfg(cfg)
  {}

  virtual ~Dataspace_noncont() {}

  Address address(l4_addr_t offset,
                  Flags flags = L4Re::Dataspace::F::RWX, l4_addr_t hot_spot = 0,
                  l4_addr_t min = 0, l4_addr_t max = ~0) const override;
  l4_ret_t copy_address(l4_addr_t offset, Flags flags, l4_addr_t *copy_addr,
                        unsigned long *copy_size) const override;

  l4_ret_t pre_allocate(L4Re::Dataspace::Offset offset,
                        L4Re::Dataspace::Size size, unsigned rights) override;

  virtual Page &page(unsigned long offs) const noexcept = 0;
  virtual Page &alloc_page(unsigned long offs) const = 0;

  unsigned long num_pages() const noexcept
  { return (size()+page_size()-1) / page_size(); }

#if 0
private:
  unsigned idx_of(unsigned long offset) const { return offset >> 12; }

  void *page(unsigned idx) const
  { return (void*)(pages[idx] & Page_addr_mask); }
  unsigned flags(unsigned idx) const { return pages[idx] & ~Page_addr_mask; }
  void page(unsigned idx, void *page, unsigned flags = 0) const
  {
    pages[idx] = (unsigned long)page & Page_addr_mask | flags
      & ~Page_addr_mask;
  }
#endif

  void free_page(Page &p) const noexcept;
  void unmap_page(Page const &p, bool ro = false) const noexcept;

public:
  l4_ret_t clear(L4Re::Dataspace::Offset offs,
                 L4Re::Dataspace::Size size) const override;

  static Dataspace_noncont *create(Q_alloc *q, unsigned long size,
                                   Single_page_alloc_base::Config cfg,
                                   Flags flags = L4Re::Dataspace::F::RWX,
                                   unsigned char page_shift = L4_PAGESHIFT);

protected:
  Single_page_alloc_base::Config cfg() const { return _cfg; }

  union
  {
    Page *_pages;
    Page _page;
  };

private:
  Address map_address(l4_addr_t offset, Flags flags) const;

  Single_page_alloc_base::Config _cfg;
};
};
