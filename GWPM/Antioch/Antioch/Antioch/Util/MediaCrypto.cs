using System;
using System.Collections.Concurrent;
using System.Security.Cryptography;
using System.Text;

namespace Antioch
{
    /// <summary>
    /// 카메라 ↔ 시청자 간 영상(H.264)·음성(AAC/Talk PCM) 전 구간 종단간 암호화(E2EE) 유틸리티.
    /// HUB 가 CAMERA_WAKE_UP_RES.var_direct_key 로 내려준 일회용 세션 키에서
    /// 목적별(DIRECT / UDP / RELAY / TALK) 256비트 AES 키를 파생하여 AES-256-GCM 으로 암복호화한다.
    ///
    /// Wire 포맷: [4B magic "CCAE"][12B nonce][ciphertext (len == plaintext)][16B GCM auth tag]
    /// </summary>
    public static class MediaCrypto
    {
        private const byte Magic0 = (byte)'C';
        private const byte Magic1 = (byte)'C';
        private const byte Magic2 = (byte)'A';
        private const byte Magic3 = (byte)'E';

        private const int MagicSize = 4;
        private const int NonceSize = 12;
        private const int TagSize = 16;
        private const int Overhead = MagicSize + NonceSize + TagSize;

        public static byte[] DeriveKey(string sessionKey, string purpose)
        {
            if (string.IsNullOrEmpty(sessionKey))
                return null;
            byte[] input = Encoding.UTF8.GetBytes($"CCA-E2EE-v1:{purpose}:{sessionKey}");
            return SHA256.HashData(input);
        }

        public static bool IsEncrypted(byte[] data)
        {
            return data != null &&
                   data.Length >= Overhead &&
                   data[0] == Magic0 &&
                   data[1] == Magic1 &&
                   data[2] == Magic2 &&
                   data[3] == Magic3;
        }

        public static byte[] Encrypt(byte[] key, byte[] plaintext)
        {
            if (key == null || key.Length != 32 || plaintext == null)
                return plaintext;

            byte[] output = new byte[Overhead + plaintext.Length];
            output[0] = Magic0;
            output[1] = Magic1;
            output[2] = Magic2;
            output[3] = Magic3;

            Span<byte> nonce = output.AsSpan(MagicSize, NonceSize);
            RandomNumberGenerator.Fill(nonce);

            Span<byte> ciphertext = output.AsSpan(MagicSize + NonceSize, plaintext.Length);
            Span<byte> tag = output.AsSpan(MagicSize + NonceSize + plaintext.Length, TagSize);

            using var aes = new AesGcm(key, TagSize);
            aes.Encrypt(nonce, plaintext, ciphertext, tag);
            return output;
        }

        public static bool TryDecrypt(byte[] key, byte[] payload, out byte[] plaintext)
        {
            plaintext = null;
            if (payload == null)
                return false;

            if (!IsEncrypted(payload))
            {
                // 하위 호환: 구버전 앱이 암호화 없이 보낸 프레임은 키가 없거나 구버전 전환 중 허용
                plaintext = payload;
                return true;
            }

            if (key == null || key.Length != 32)
                return false;

            int cipherLen = payload.Length - Overhead;
            byte[] plain = new byte[cipherLen];

            ReadOnlySpan<byte> nonce = payload.AsSpan(MagicSize, NonceSize);
            ReadOnlySpan<byte> ciphertext = payload.AsSpan(MagicSize + NonceSize, cipherLen);
            ReadOnlySpan<byte> tag = payload.AsSpan(MagicSize + NonceSize + cipherLen, TagSize);

            try
            {
                using var aes = new AesGcm(key, TagSize);
                aes.Decrypt(nonce, ciphertext, tag, plain);
                plaintext = plain;
                return true;
            }
            catch (CryptographicException)
            {
                return false;
            }
        }
    }

    /// <summary>
    /// HUB TCP 릴레이 영상(AV_FRAME) 및 양방향 음성(TALK_AUDIO)용 시청자별/현재 시청 세션 E2EE 키 보관소.
    /// </summary>
    public static class MediaSessionKeys
    {
        private static readonly ConcurrentDictionary<long, string> cameraViewerSecrets = new();
        private static volatile string viewerSecret;

        public static void SetCameraKey(long viewerPlayerId, string directKey)
        {
            if (viewerPlayerId <= 0 || string.IsNullOrEmpty(directKey))
                return;
            cameraViewerSecrets[viewerPlayerId] = directKey;
        }

        public static void RemoveCameraKey(long viewerPlayerId)
        {
            cameraViewerSecrets.TryRemove(viewerPlayerId, out _);
        }

        public static void ClearCameraKeys()
        {
            cameraViewerSecrets.Clear();
        }

        public static bool TryGetCameraKey(long viewerPlayerId, string purpose, out byte[] key)
        {
            key = null;
            if (!cameraViewerSecrets.TryGetValue(viewerPlayerId, out string secret) || string.IsNullOrEmpty(secret))
                return false;
            key = MediaCrypto.DeriveKey(secret, purpose);
            return key != null;
        }

        public static void SetViewerKey(string directKey)
        {
            if (!string.IsNullOrEmpty(directKey))
                viewerSecret = directKey;
        }

        public static void ClearViewerKey()
        {
            viewerSecret = null;
        }

        public static bool TryGetViewerKey(string purpose, out byte[] key)
        {
            key = null;
            string secret = viewerSecret;
            if (string.IsNullOrEmpty(secret))
                return false;
            key = MediaCrypto.DeriveKey(secret, purpose);
            return key != null;
        }
    }
}
