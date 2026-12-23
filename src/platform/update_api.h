// platform/update_api.h
// Copyright Rien Gupta <rgupta9@scu.edu>
// BSD 3-Clause

#pragma once

#include <stdint.h>

enum eot_update_state_t {
  EOT_UPDATE_IDLE = 0,
  EOT_UPDATE_CHECKING = 1,
  EOT_UPDATE_CURRENT = 2,
  EOT_UPDATE_AVAILABLE = 3,
  EOT_UPDATE_DOWNLOADING = 4,
  EOT_UPDATE_READY = 5,
  EOT_UPDATE_FAILED = 6
};

enum eot_update_flag_t { EOT_UPDATE_APP = 1, EOT_UPDATE_CONTENT = 2 };

struct eot_update_info {
  int32_t state;
  int32_t flags;
  int32_t percent;
  int32_t megabytes;
};
