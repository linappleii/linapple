/* SPDX-License-Identifier: GPL-2.0-only */
#include "mcp_states.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "mcp_buf.h"

enum {
  states_dir_mode = 0700,
};

static const char state_ext[] = ".state";

static bool mkdir_p(const char* path) {
  char tmp[512];
  size_t len = strlen(path);
  if (len == 0 || len >= sizeof(tmp)) {
    return false;
  }
  memcpy(tmp, path, len + 1U);
  for (size_t i = 1; i < len; ++i) {
    if (tmp[i] == '/') {
      tmp[i] = '\0';
      if (mkdir(tmp, states_dir_mode) != 0 && errno != EEXIST) {
        return false;
      }
      tmp[i] = '/';
    }
  }
  if (mkdir(tmp, states_dir_mode) != 0 && errno != EEXIST) {
    return false;
  }
  return true;
}

static bool is_valid_state_name(const char* name) {
  if (name == NULL || name[0] == '\0') {
    return false;
  }
  size_t len = strlen(name);
  if (len > 64U) {
    return false;
  }
  if (!isalnum((unsigned char)name[0])) {
    return false;
  }
  if (strstr(name, "..") != NULL) {
    return false;
  }
  for (size_t i = 0; i < len; ++i) {
    unsigned char ch = (unsigned char)name[i];
    if (!isalnum(ch) && ch != '.' && ch != '_' && ch != '-') {
      return false;
    }
  }
  return true;
}

bool mcp_states_init(McpStateStore* store, const char* dir) {
  if (store == NULL || dir == NULL || dir[0] == '\0') {
    return false;
  }
  if (!mkdir_p(dir)) {
    return false;
  }
  struct stat st;
  if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) {
    return false;
  }
  size_t len = strlen(dir);
  while (len > 1U && dir[len - 1U] == '/') {
    --len;
  }
  if (len >= sizeof(store->dir)) {
    return false;
  }
  memcpy(store->dir, dir, len);
  store->dir[len] = '\0';
  return true;
}

bool mcp_states_resolve(const McpStateStore* store, const char* name,
                        McpBuf* out_path, McpBuf* err_out) {
  if (store == NULL || !is_valid_state_name(name)) {
    mcp_buf_append_str(
        err_out,
        "invalid save-state name: must match ^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$ "
        "without '..'");
    return false;
  }
  mcp_buf_clear(out_path);
  mcp_buf_append_str(out_path, store->dir);
  mcp_buf_append_char(out_path, '/');
  mcp_buf_append_str(out_path, name);
  size_t nlen = strlen(name);
  const size_t ext_len = sizeof(state_ext) - 1U;
  if (!(nlen >= ext_len && strcmp(name + nlen - ext_len, state_ext) == 0)) {
    mcp_buf_append_str(out_path, state_ext);
  }
  return !out_path->oom;
}

bool mcp_states_list_json(const McpStateStore* store, McpBuf* out_json,
                          McpBuf* err_out) {
  DIR* d = opendir(store->dir);
  if (d == NULL) {
    mcp_buf_append_str(err_out, "failed to open states directory");
    return false;
  }
  mcp_buf_clear(out_json);
  mcp_buf_append_str(out_json, "{\"states\":[");
  bool first = true;
  struct dirent* ent = NULL;
  while ((ent = readdir(d)) != NULL) {
    if (ent->d_name[0] == '.') {
      continue;
    }
    char full[1024];
    int n = snprintf(full, sizeof(full), "%s/%s", store->dir, ent->d_name);
    if (n < 0 || (size_t)n >= sizeof(full)) {
      continue;
    }
    struct stat st;
    if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) {
      continue;
    }
    size_t namelen = strlen(ent->d_name);
    const size_t ext_len = sizeof(state_ext) - 1U;
    if (namelen > ext_len &&
        strcmp(ent->d_name + namelen - ext_len, state_ext) == 0) {
      namelen -= ext_len;
    }
    char ts[32] = "";
    struct tm tm_utc;
    if (gmtime_r(&st.st_mtime, &tm_utc) != NULL &&
        strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", &tm_utc) == 0) {
      ts[0] = '\0';
    }

    if (!first) {
      mcp_buf_append_char(out_json, ',');
    }
    first = false;
    mcp_buf_append_str(out_json, "{\"name\":");
    mcp_buf_append_json_str(out_json, ent->d_name, namelen);
    mcp_buf_append_str(out_json, ",\"size_bytes\":");
    mcp_buf_append_int(out_json, (long long)st.st_size);
    mcp_buf_append_str(out_json, ",\"modified\":");
    mcp_buf_append_json_cstr(out_json, ts);
    mcp_buf_append_char(out_json, '}');
  }
  closedir(d);
  mcp_buf_append_str(out_json, "]}");
  return !out_json->oom;
}

bool mcp_states_delete(const McpStateStore* store, const char* name,
                       McpBuf* err_out) {
  McpBuf path;
  mcp_buf_init(&path);
  if (!mcp_states_resolve(store, name, &path, err_out)) {
    mcp_buf_free(&path);
    return false;
  }
  if (unlink(path.data) != 0) {
    mcp_buf_append_str(err_out, "failed to delete save state: ");
    mcp_buf_append_str(err_out, strerror(errno));
    mcp_buf_free(&path);
    return false;
  }
  mcp_buf_free(&path);
  return true;
}
