// 4x4 matrices of Direct3D: row vector * matrix
static __m128 m_row(const float* m, __m128 v)       // row vector * matrix
{
    __m128 r = _mm_mul_ps(_mm_shuffle_ps(v, v, 0x00), _mm_loadu_ps(m));
    r = _mm_add_ps(r, _mm_mul_ps(_mm_shuffle_ps(v, v, 0x55), _mm_loadu_ps(m + 4)));
    r = _mm_add_ps(r, _mm_mul_ps(_mm_shuffle_ps(v, v, 0xAA), _mm_loadu_ps(m + 8)));
    return _mm_add_ps(r, _mm_mul_ps(_mm_shuffle_ps(v, v, 0xFF), _mm_loadu_ps(m + 12)));
}
static void m_mul(float* o, const float* a, const float* b)
{
    float t[16]; int i;
    for (i = 0; i < 4; i++) _mm_storeu_ps(t + i * 4, m_row(b, _mm_loadu_ps(a + i * 4)));
    memcpy(o, t, 64);
}
static float m_inv(float* o, const float* m)        // returns the determinant; 0: not possible
{
    float s0 = m[0] * m[5] - m[4] * m[1], s1 = m[0] * m[6] - m[4] * m[2], s2 = m[0] * m[7] - m[4] * m[3];
    float s3 = m[1] * m[6] - m[5] * m[2], s4 = m[1] * m[7] - m[5] * m[3], s5 = m[2] * m[7] - m[6] * m[3];
    float c5 = m[10] * m[15] - m[14] * m[11], c4 = m[9] * m[15] - m[13] * m[11], c3 = m[9] * m[14] - m[13] * m[10];
    float c2 = m[8] * m[15] - m[12] * m[11], c1 = m[8] * m[14] - m[12] * m[10], c0 = m[8] * m[13] - m[12] * m[9];
    float d = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0, i, t[16];
    if (d == 0) return 0;
    i = 1.0f / d;
    t[0] = (m[5] * c5 - m[6] * c4 + m[7] * c3) * i;     t[1] = (-m[1] * c5 + m[2] * c4 - m[3] * c3) * i;
    t[2] = (m[13] * s5 - m[14] * s4 + m[15] * s3) * i;  t[3] = (-m[9] * s5 + m[10] * s4 - m[11] * s3) * i;
    t[4] = (-m[4] * c5 + m[6] * c2 - m[7] * c1) * i;    t[5] = (m[0] * c5 - m[2] * c2 + m[3] * c1) * i;
    t[6] = (-m[12] * s5 + m[14] * s2 - m[15] * s1) * i; t[7] = (m[8] * s5 - m[10] * s2 + m[11] * s1) * i;
    t[8] = (m[4] * c4 - m[5] * c2 + m[7] * c0) * i;     t[9] = (-m[0] * c4 + m[1] * c2 - m[3] * c0) * i;
    t[10] = (m[12] * s4 - m[13] * s2 + m[15] * s0) * i; t[11] = (-m[8] * s4 + m[9] * s2 - m[11] * s0) * i;
    t[12] = (-m[4] * c3 + m[5] * c1 - m[6] * c0) * i;   t[13] = (m[0] * c3 - m[1] * c1 + m[2] * c0) * i;
    t[14] = (-m[12] * s3 + m[13] * s1 - m[14] * s0) * i; t[15] = (m[8] * s3 - m[9] * s1 + m[10] * s0) * i;
    memcpy(o, t, 64);
    return d;
}
