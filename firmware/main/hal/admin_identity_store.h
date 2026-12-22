/* SPDX-License-Identifier: MIT */
#pragma once

#include "admin_security.h"

namespace admin {

enum class IdentityState { Missing, Valid, Error };

// Only Valid supplies a usable certificate and private key.
IdentityState read_identity(Identity& out);

// Import a verified pair only if the device has no stored identity.
bool restore_identity(const Identity& identity);

}  // namespace admin
