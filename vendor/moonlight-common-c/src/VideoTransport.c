#include "Limelight-internal.h"
#include "VideoTransport.h"

void VideoTransportObserve(PRTP_VIDEO_QUEUE queue, int bytes, bool received) {
    TfbVideoTick(&queue->feedback, PltGetMicroseconds(), false);
    if (received && bytes >= 0) {
        TfbVideoReceive(&queue->feedback, (unsigned)bytes);
        /* Preserve the legacy media path for empty datagrams (timeout result),
         * but account for their actual arrival and rejection. */
        if (bytes == 0) {
            TfbVideoReject(&queue->feedback);
        }
    }
}

int VideoTransportProcess(PRTP_VIDEO_QUEUE queue, char* buffer, int decryptedSize,
                          char* encryptedBuffer, int bytes, bool encrypted,
                          PPLT_CRYPTO_CONTEXT decryptionCtx) {
    int minSize = (int)sizeof(RTP_PACKET) + (encrypted ? (int)sizeof(ENC_VIDEO_HEADER) : 0);
    if (bytes < minSize) {
        goto rejected;
    }
    if (encrypted) {
        PENC_VIDEO_HEADER encHeader = (PENC_VIDEO_HEADER)encryptedBuffer;
        /* This is an UNAUTHENTICATED early discard, as in the existing receive
         * path. Only the raw socket counters may observe it. It must never
         * create/close a FEC block or supply a trusted original denominator. */
        if (encHeader->frameNumber && LE32(encHeader->frameNumber) < RtpvGetCurrentFrameNumber(queue)) {
            goto rejected;
        }
        if (!PltDecryptMessage(decryptionCtx, ALGORITHM_AES_GCM, 0,
                               (unsigned char*)StreamConfig.remoteInputAesKey, sizeof(StreamConfig.remoteInputAesKey),
                               encHeader->iv, sizeof(encHeader->iv),
                               encHeader->tag, sizeof(encHeader->tag),
                               (unsigned char*)(encHeader + 1), bytes - sizeof(ENC_VIDEO_HEADER),
                               (unsigned char*)buffer, &bytes)) {
            Limelog("Failed to decrypt video packet!\n");
            goto rejected;
        }
    }

    PRTP_PACKET packet = (PRTP_PACKET)buffer;
    packet->sequenceNumber = BE16(packet->sequenceNumber);
    packet->timestamp = BE32(packet->timestamp);
    packet->ssrc = BE32(packet->ssrc);
    int status = RtpvAddPacket(queue, packet, bytes, (PRTPV_QUEUE_ENTRY)&buffer[decryptedSize]);
    if (status == RTPF_RET_QUEUED) {
        return status;
    }
rejected:
    TfbVideoReject(&queue->feedback);
    return RTPF_RET_REJECTED;
}
