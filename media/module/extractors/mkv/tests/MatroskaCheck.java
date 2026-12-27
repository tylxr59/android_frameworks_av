// SPDX-License-Identifier: Apache-2.0
import android.media.*;
import java.io.*;
import java.nio.ByteBuffer;
import java.security.MessageDigest;

// Run with app_process and the two matched coreless control files, generic first.
public final class MatroskaCheck {
    static String test(String path) throws Exception {
        MediaExtractor extractor = new MediaExtractor();
        MediaCodec codec = null;
        try (FileInputStream file = new FileInputStream(path)) {
            extractor.setDataSource(file.getFD());
            if (extractor.getTrackCount() != 1) throw new AssertionError("track count");
            extractor.selectTrack(0);
            MediaFormat f = extractor.getTrackFormat(0);
            String decoder = new MediaCodecList(MediaCodecList.REGULAR_CODECS).findDecoderForFormat(f);
            System.out.println("mime=" + f.getString(MediaFormat.KEY_MIME) + " channels="
                    + f.getInteger(MediaFormat.KEY_CHANNEL_COUNT) + " decoder=" + decoder);
            if (f.getInteger(MediaFormat.KEY_CHANNEL_COUNT) != 6 ||
                    !"audio/vnd.dts.hd".equals(f.getString(MediaFormat.KEY_MIME)) ||
                    !"c2.ffmpeg.dts.hd.decoder".equals(decoder)) throw new AssertionError("routing");
            codec = MediaCodec.createByCodecName(decoder);
            codec.configure(f, null, null, 0);
            codec.start();
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            MessageDigest hash = MessageDigest.getInstance("SHA-256");
            int[] lengths = {68, 17040, 17056};
            long[] times = {0, 21000, 43000};
            int sent = 0, bytes = 0;
            boolean eos = false;
            long deadline = System.nanoTime() + 15000000000L;
            while (true) {
                if (System.nanoTime() > deadline) throw new AssertionError("timeout");
                int i = eos ? -1 : codec.dequeueInputBuffer(5000);
                if (i >= 0) {
                    int size = extractor.readSampleData(codec.getInputBuffer(i), 0);
                    if (size < 0) {
                        codec.queueInputBuffer(i, 0, 0, 64000, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                        eos = true;
                    } else {
                        if (sent >= 3 || size != lengths[sent] || extractor.getSampleTime() != times[sent])
                            throw new AssertionError("sample changed");
                        codec.queueInputBuffer(i, 0, size, times[sent++], 0);
                        extractor.advance();
                    }
                }
                int j = codec.dequeueOutputBuffer(info, 5000);
                if (j < 0) continue;
                if (info.size > 0) {
                    MediaFormat out = codec.getOutputFormat(j);
                    if (out.getInteger(MediaFormat.KEY_SAMPLE_RATE) != 48000 ||
                            out.getInteger(MediaFormat.KEY_CHANNEL_COUNT) != 2 ||
                            out.getInteger(MediaFormat.KEY_PCM_ENCODING, 2) != 2 || info.size % 4 != 0)
                        throw new AssertionError("output format");
                    ByteBuffer pcm = codec.getOutputBuffer(j);
                    if (pcm.remaining() != info.size) throw new AssertionError("size");
                    hash.update(pcm);
                    bytes += info.size;
                }
                codec.releaseOutputBuffer(j, false);
                if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break;
            }
            if (!eos || sent != 3 || bytes != 3072 * 4) throw new AssertionError("frame count");
            String digest = java.util.Base64.getEncoder().encodeToString(hash.digest());
            System.out.println("frames=" + bytes/4 + " pcmSHA256=" + digest);
            return digest;
        } finally {
            if (codec != null) codec.release();
            extractor.release();
        }
    }
    public static void main(String[] args) throws Exception {
        if (args.length != 2) throw new IllegalArgumentException("generic.mkv lossless.mkv");
        String reference = null;
        for (int pass = 0; pass < 10; ++pass) {
            for (int i = 0; i < 2; ++i) {
                int index = (pass + i) % 2;
                System.out.println("pass=" + pass + " control=" + index);
                String digest = test(args[index]);
                if (reference == null) reference = digest;
                if (!reference.equals(digest)) throw new AssertionError("different PCM");
            }
        }
        System.out.println("PASS");
    }
}
