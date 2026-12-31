# SPDX-License-Identifier: GPL-3.0-or-later
"""What the client raises."""


class OstinatoError(Exception):
    """status and code are those of the answer; code is "" without a JSON body."""

    def __init__(self, message, *, status=None, code="", issues=None, job=None,
                 retry_after=None):
        super().__init__(f"{code}: {message}" if code else message)
        self.status = status
        self.code = code
        self.message = message
        self.issues = issues or []
        self.job = job
        self.retry_after = retry_after


class AuthError(OstinatoError):
    """401: no valid key."""


class ForbiddenError(OstinatoError):
    """403: the key may not do that."""


class NotFoundError(OstinatoError):
    """404."""


class ConflictError(OstinatoError):
    """409: what is there does not allow it."""


class ValidationError(OstinatoError):
    """422: issues says what is wrong."""


class RateLimitedError(OstinatoError):
    """429."""


class ConnectionFailed(OstinatoError):
    """No answer: whether the Controller did what was asked is not known."""


BY_STATUS = {401: AuthError, 403: ForbiddenError, 404: NotFoundError,
             409: ConflictError, 422: ValidationError, 429: RateLimitedError}
