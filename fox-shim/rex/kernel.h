#pragma once
#include <rex/kernel/heap.h>
namespace fox { rex::kernel::GuestAddressSpace* Memory(); }
#define REX_KERNEL_MEMORY() (::fox::Memory())
