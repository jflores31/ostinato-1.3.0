# SPDX-License-Identifier: GPL-3.0-or-later
"""Client of the REST API of ostinato-controller."""

from .client import Client, Reservation
from .errors import (AuthError, ConflictError, ConnectionFailed,
                     ForbiddenError, NotFoundError, OstinatoError,
                     RateLimitedError, ValidationError)
