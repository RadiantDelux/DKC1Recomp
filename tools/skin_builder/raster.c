/* The inner loop of build_skin.rasterize, for models with many triangles. */
#include <math.h>
void raster(int ntri, const int *tris, const double *sx, const double *sy, const double *q, const double *uv,
            const double *vcol, const double *tex, int th, int tw, int size, const double *light_dir,
            double *img, double *depth, unsigned char *alpha)
{
    for (int k = 0; k < ntri; k++) {
        const int *t = tris + 3 * k;
        double x0f = fmin(sx[t[0]], fmin(sx[t[1]], sx[t[2]])), x1f = fmax(sx[t[0]], fmax(sx[t[1]], sx[t[2]]));
        double y0f = fmin(sy[t[0]], fmin(sy[t[1]], sy[t[2]])), y1f = fmax(sy[t[0]], fmax(sy[t[1]], sy[t[2]]));
        int x0 = (int)x0f, x1 = (int)x1f + 1, y0 = (int)y0f, y1 = (int)y1f + 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > size - 1) x1 = size - 1;
        if (y1 > size - 1) y1 = size - 1;
        if (x1 < x0 || y1 < y0) continue;
        double ax = sx[t[0]], ay = sy[t[0]], bx = sx[t[1]], by = sy[t[1]], cx = sx[t[2]], cy = sy[t[2]];
        double den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
        if (fabs(den) < 1e-9) continue;
        const double *A = q + 3 * t[0], *B = q + 3 * t[1], *C = q + 3 * t[2];
        double u[3] = {B[0]-A[0], B[1]-A[1], B[2]-A[2]}, v[3] = {C[0]-A[0], C[1]-A[1], C[2]-A[2]};
        double n[3] = {u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0]};
        double len = sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]) + 1e-12;
        double s = (n[2] < 0 ? -1.0 : 1.0) / len;
        double dot = s * (n[0]*light_dir[0] + n[1]*light_dir[1] + n[2]*light_dir[2]);
        double light = 0.55 + 0.6 * (dot > 0 ? dot : 0);
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                double gx = x + 0.5, gy = y + 0.5;
                double a = ((by - cy) * (gx - cx) + (cx - bx) * (gy - cy)) / den;
                double b = ((cy - ay) * (gx - cx) + (ax - cx) * (gy - cy)) / den;
                double c = 1 - a - b;
                if (a < -1e-6 || b < -1e-6 || c < -1e-6) continue;
                double z = a * A[2] + b * B[2] + c * C[2];
                long at = (long)y * size + x;
                if (!(z > depth[at])) continue;
                const double *col;
                double mix[3];
                if (vcol) {
                    for (int i = 0; i < 3; i++)
                        mix[i] = a * vcol[3*t[0]+i] + b * vcol[3*t[1]+i] + c * vcol[3*t[2]+i];
                    col = mix;
                } else {
                    double U = a * uv[2*t[0]] + b * uv[2*t[1]] + c * uv[2*t[2]];
                    double V = a * uv[2*t[0]+1] + b * uv[2*t[1]+1] + c * uv[2*t[2]+1];
                    U -= floor(U); V -= floor(V);
                    int px = (int)(U * tw) % tw, py = (int)(V * th) % th;
                    col = tex + 3 * ((long)py * tw + px);
                }
                for (int i = 0; i < 3; i++) {
                    double val = col[i] * light;
                    img[3 * at + i] = val < 0 ? 0 : val > 255 ? 255 : val;
                }
                depth[at] = z;
                alpha[at] = 1;
            }
    }
}
