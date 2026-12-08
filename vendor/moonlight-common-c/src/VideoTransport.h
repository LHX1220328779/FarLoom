#pragma once

/* Internal receive boundary, also used by packet-only native fixtures.
 * Call Observe exactly once per socket result before any media rejection.
 * Process retains the original RtpvAddPacket ownership contract. */
void VideoTransportObserve(PRTP_VIDEO_QUEUE queue, int bytes, bool received);
int VideoTransportProcess(PRTP_VIDEO_QUEUE queue, char* buffer, int decryptedSize,
                          char* encryptedBuffer, int bytes, bool encrypted,
                          PPLT_CRYPTO_CONTEXT decryptionCtx);
