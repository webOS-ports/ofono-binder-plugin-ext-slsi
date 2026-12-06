/*
 * oFono binder plugin extension for Samsung SLSI (Shannon) modems
 *
 * Copyright (C) 2026 Herman van Hazendonk <github.com@herrie.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */

#ifndef FAKE_PROP_H
#define FAKE_PROP_H

/* Android properties for the tests: slsi_prop_get() reads these */
void fake_prop_set(const char* key, const char* value); /* NULL unsets */
void fake_prop_clear(void);

#endif /* FAKE_PROP_H */
