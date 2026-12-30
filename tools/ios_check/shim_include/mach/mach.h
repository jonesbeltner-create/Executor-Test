#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef unsigned int mach_port_t;
typedef int kern_return_t;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
typedef uint32_t mach_msg_type_number_t;
typedef int vm_prot_t;
typedef int vm_region_flavor_t;
typedef struct vm_region_basic_info_64 {
  vm_prot_t protection;
  vm_prot_t max_protection;
  unsigned int inheritance;
  unsigned int shared;
  unsigned int reserved;
  uint64_t offset;
  unsigned int user_tag;
  unsigned int pages_resident;
  unsigned int pages_shared_now_private;
  unsigned int pages_swapped_out;
  unsigned int pages_dirtied;
  unsigned int ref_count;
  unsigned int shadow_depth;
  unsigned char external_pager;
  unsigned char share_mode;
  unsigned char is_submap;
  unsigned char max_protection2;
  unsigned int pages_reusable;
} vm_region_basic_info_data_64_t;
typedef int* vm_region_info_t;
#define VM_REGION_BASIC_INFO_64 9
#define VM_REGION_BASIC_INFO_COUNT_64 9
#define VM_PROT_READ 1
#define VM_PROT_WRITE 2
#define VM_PROT_EXECUTE 4
#define KERN_SUCCESS 0
#define MACH_PORT_NULL 0
mach_port_t mach_task_self(void);
kern_return_t mach_vm_region(mach_port_t target_task, mach_vm_address_t* address,
                             mach_vm_size_t* size, vm_region_flavor_t flavor,
                             vm_region_info_t info, mach_msg_type_number_t* info_count,
                             mach_port_t* object_name);
#ifdef __cplusplus
}
#endif
