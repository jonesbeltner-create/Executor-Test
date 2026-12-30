#pragma once
#include <mach/mach.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef uint64_t vm_address_t;
typedef uint64_t vm_size_t;
kern_return_t vm_region_64(mach_port_t target_task, vm_address_t* address,
                           vm_size_t* size, vm_region_flavor_t flavor,
                           vm_region_info_t info, mach_msg_type_number_t* info_count,
                           mach_port_t* object_name);
#ifdef __cplusplus
}
#endif
