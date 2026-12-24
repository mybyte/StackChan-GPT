# SPDX-License-Identifier: MIT
"""Export requirements shared by the trainer and the Studio progress display."""


def problems(hits, positives, false, negatives, transcription_check):
    """Compare integer counts so a small set cannot round up a false allowance."""
    if transcription_check:
        return hits * 5 < positives * 4, false * 100 > negatives
    return hits * 4 < positives * 3, false != 0
