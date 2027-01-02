#ifndef UNITEDONE_C_API_H
#define UNITEDONE_C_API_H

#include <stddef.h>
#include <stdint.h>

#include "unitedone/export.hpp"

#ifdef __cplusplus
extern "C" {
#endif

#define U1_API_VERSION 1

/* Return convention: 0 on success, negative error code on failure, and for
 * string-output functions a positive value equal to the required buffer size
 * (including the trailing NUL) when the caller's buffer is null or too small.
 * u1_last_error() returns a human readable description of the last failure. */
enum {
  U1_OK = 0,
  U1_ERR_NOT_ATTACHED = 1,
  U1_ERR_MODULE_NOT_FOUND = 2,
  U1_ERR_OFFSET_MISSING = 3,
  U1_ERR_INVALID_OFFSETS = 4,
  U1_ERR_MEMORY_READ = 5,
  U1_ERR_MEMORY_WRITE = 6,
  U1_ERR_INVALID_ARGUMENT = 7,
  U1_ERR_UNSUPPORTED = 8,
  U1_ERR_IO = 9,
  U1_ERR_PERMISSION_DENIED = 10,
  U1_ERR_TIMEOUT = 11,
  U1_ERR_EXECUTION = 12,
  U1_ERR_INVALID_JSON = 13,
  U1_ERR_NOT_FOUND = 14,
  U1_ERR_ALREADY_EXISTS = 15
};

typedef struct u1_context u1_context;

typedef struct u1_error {
  int code;
  char message[256];
} u1_error;

U1_API u1_context* u1_create(void);
U1_API void u1_destroy(u1_context* ctx);
U1_API int u1_api_version(void);
U1_API const char* u1_last_error(u1_context* ctx);

/* ---- Offsets ----------------------------------------------------------- */
/* Applies a JSON offset set (see include/unitedone/offsets.hpp) on top of the
 * built-in Windows 0.751 table. Must be called before attaching. */
U1_API int u1_load_offsets_json(u1_context* ctx, const char* json);
/* Returns the current table as JSON (owned by ctx, valid until next call). */
U1_API const char* u1_offsets_json(u1_context* ctx);
U1_API int u1_offset_count(u1_context* ctx);
U1_API int u1_has_offset(u1_context* ctx, const char* path);
U1_API uint64_t u1_offset_value(u1_context* ctx, const char* path, int* ok);

/* ---- Process / attach --------------------------------------------------- */
/* Attach to an external process by pid (Android/Windows). */
U1_API int u1_attach_pid(u1_context* ctx, int pid);
/* Attach in-process (iOS/Android injected dylib/.so, or Windows DLL). */
U1_API int u1_attach_self(u1_context* ctx);
U1_API int u1_is_attached(u1_context* ctx);
U1_API uint64_t u1_main_base(u1_context* ctx);
U1_API uint64_t u1_hyperion_base(u1_context* ctx);
U1_API int u1_process_read(u1_context* ctx, uint64_t address, void* out, int size);
U1_API int u1_process_write(u1_context* ctx, uint64_t address, const void* in, int size);

/* ---- Roblox game -------------------------------------------------------- */
U1_API uint64_t u1_datamodel(u1_context* ctx);
U1_API uint64_t u1_script_context(u1_context* ctx);
U1_API int64_t u1_place_id(u1_context* ctx, int* ok);
U1_API int u1_game_loaded(u1_context* ctx, int* ok);
U1_API uint64_t u1_find_first_child(u1_context* ctx, uint64_t instance, const char* name,
                                    int recursive);
U1_API uint64_t u1_find_first_child_of_class(u1_context* ctx, uint64_t instance,
                                             const char* class_name, int recursive);
U1_API int u1_instance_name(u1_context* ctx, uint64_t instance, char* out, int out_size);
U1_API uint64_t u1_instance_parent(u1_context* ctx, uint64_t instance);
U1_API int u1_instance_children(u1_context* ctx, uint64_t instance, uint64_t* out,
                                int capacity);
U1_API int u1_task_job_count(u1_context* ctx);
U1_API int u1_task_job_name(u1_context* ctx, int index, char* out, int out_size);
/* Read-only diagnostics of the loaded offset set against the live process. */
U1_API int u1_run_self_test(u1_context* ctx, char* out_json, int out_size);
/* Polls until the DataModel pointer chain resolves or timeout_ms elapses. */
U1_API int u1_wait_for_datamodel(u1_context* ctx, int timeout_ms);

/* ---- Executor ----------------------------------------------------------- */
U1_API int u1_execute(u1_context* ctx, const char* source, const char* chunk_name,
                      char* out_message, int out_size);
/* Runs a precompiled Luau bytecode chunk (standard opcodes; encoded with the
 * loaded opcode map before luau_load). Requires u1_opcode_map_load first. */
U1_API int u1_probe(u1_context* ctx, char* out_message, int out_size);
U1_API int u1_execute_bytecode(u1_context* ctx, const void* bytecode, int size,
                               const char* chunk_name, char* out_message, int out_size);
U1_API int u1_set_identity(u1_context* ctx, int identity);
U1_API int u1_get_identity(u1_context* ctx);
U1_API int u1_set_workspace(u1_context* ctx, const char* directory);
U1_API int u1_read_file(u1_context* ctx, const char* path, char* out, int out_size);
U1_API int u1_write_file(u1_context* ctx, const char* path, const char* data, int append);
U1_API int u1_delete_file(u1_context* ctx, const char* path);
U1_API int u1_make_folder(u1_context* ctx, const char* path);
U1_API int u1_delete_folder(u1_context* ctx, const char* path);
U1_API int u1_file_exists(u1_context* ctx, const char* path, int* is_folder);
U1_API int u1_list_files(u1_context* ctx, const char* path, char* out, int out_size);
U1_API int u1_set_clipboard(u1_context* ctx, const char* text);
U1_API int u1_get_clipboard(u1_context* ctx, char* out, int out_size);
U1_API int u1_http_request(u1_context* ctx, const char* method, const char* url,
                           const char* headers_json, const char* body, char* out,
                           int out_size);

/* ---- Luau bytecode / opcode permutation --------------------------------- */
/* Reads OpcodeLookupTable and OpcodeDecodeTable (256 bytes each) from the
 * attached game module and builds the standard<->wire opcode map. */
U1_API int u1_opcode_map_load(u1_context* ctx);
/* Builds the map from caller-supplied tables (e.g. dumped on another host).
 * Both arrays must be permutations of 0..255. */
U1_API int u1_opcode_map_set_tables(u1_context* ctx, const uint8_t* lookup_wire_to_internal,
                                    const uint8_t* decode_internal_to_standard);
U1_API int u1_opcode_map_loaded(u1_context* ctx);
U1_API int u1_opcode_map_is_identity(u1_context* ctx);
/* Single-opcode translation; returns -1 when no valid map is loaded. */
U1_API int u1_opcode_encode(u1_context* ctx, int standard_opcode);
U1_API int u1_opcode_decode(u1_context* ctx, int wire_opcode);
/* Rewrites a Luau bytecode chunk from standard opcodes to the build's wire
 * opcodes. Returns U1_OK on success, the required output size when `out` is
 * null or too small, or a negative error code on failure. */
U1_API int u1_encode_bytecode(u1_context* ctx, const void* in, int in_size, void* out,
                              int out_size);

/* ---- Local test console (127.0.0.1 only) -------------------------------- */
/* Starts the embedded HTTP server + Safari/Chrome test page. Returns 0 on
 * success; u1_server_port() reports the bound port (useful with port 0).
 * POST endpoints require the token via X-UnitedOne-Token (empty = no auth). */
U1_API int u1_server_start(u1_context* ctx, int port, const char* token);
U1_API int u1_server_stop(u1_context* ctx);
U1_API int u1_server_port(u1_context* ctx);
/* Optional log file exposed read-only at GET /log on the test console. */
U1_API int u1_set_log_file(u1_context* ctx, const char* path);

#ifdef __cplusplus
}
#endif

#endif /* UNITEDONE_C_API_H */
