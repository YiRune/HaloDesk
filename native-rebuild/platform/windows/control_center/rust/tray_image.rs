// Adapted from Smooth (54532c464760170e32c128003fa35e560bff170e,
// crates/platform/src/image.rs). Copyright (c) 2026 Smooth contributors,
// GPL-3.0-only (see vendor/smooth/LICENSE-GPL-3.0). Ported 2026-12-26.
//! Tray icon pixel extraction from Win32 `HICON` handles without WIC or image crates.

use std::mem::size_of;
use windows::Win32::Graphics::Gdi::{
    DeleteObject, GetDC, GetDIBits, GetObjectW, ReleaseDC, BITMAP, BITMAPINFO, BITMAPINFOHEADER,
    DIB_RGB_COLORS, HBITMAP, HDC,
};
use windows::Win32::UI::WindowsAndMessaging::{GetIconInfo, HICON, ICONINFO};

/// Maximum accepted icon side length in pixels to guard against malformed GDI bitmaps.
const MAX_ICON_DIM: u32 = 512;

/// Premultiplied BGRA pixels.
#[derive(Clone, PartialEq)]
pub struct Pixels {
    pub w: u32,
    pub h: u32,
    pub bgra: Vec<u8>,
}

impl std::fmt::Debug for Pixels {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}x{}", self.w, self.h)
    }
}

struct OwnedBitmap(HBITMAP);
impl Drop for OwnedBitmap {
    fn drop(&mut self) {
        if !self.0.is_invalid() {
            unsafe {
                let _ = DeleteObject(self.0.into());
            }
        }
    }
}

struct ScreenDc(HDC);
impl ScreenDc {
    fn acquire() -> Option<Self> {
        let dc = unsafe { GetDC(None) };
        (!dc.is_invalid()).then_some(Self(dc))
    }
}
impl Drop for ScreenDc {
    fn drop(&mut self) {
        if !self.0.is_invalid() {
            unsafe {
                let _ = ReleaseDC(None, self.0);
            }
        }
    }
}

/// Reads a GDI bitmap into top-down 32-bit BGRA bytes within `max_w` x `max_h`. Does not free `b`.
fn from_hbitmap(b: HBITMAP, max_w: u32, max_h: u32) -> Option<Pixels> {
    if b.is_invalid() {
        return None;
    }
    unsafe {
        let mut m = BITMAP::default();
        if GetObjectW(b.into(), size_of::<BITMAP>() as i32, Some(&mut m as *mut _ as _)) == 0 {
            return None;
        }
        if m.bmWidth <= 0 || m.bmHeight == 0 || m.bmHeight == i32::MIN {
            return None;
        }
        let w = m.bmWidth as u32;
        let h = m.bmHeight.unsigned_abs();
        if w > max_w || h > max_h {
            return None;
        }
        let byte_len = (w as usize).checked_mul(h as usize)?.checked_mul(4)?;
        let mut bi = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: m.bmWidth,
                biHeight: -(h as i32),
                biPlanes: 1,
                biBitCount: 32,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut bgra = vec![0u8; byte_len];
        let dc = ScreenDc::acquire()?;
        let lines = GetDIBits(dc.0, b, 0, h, Some(bgra.as_mut_ptr() as _), &mut bi, DIB_RGB_COLORS);
        (lines != 0).then_some(Pixels { w, h, bgra })
    }
}

fn premultiply(p: &mut Pixels) {
    for q in p.bgra.chunks_exact_mut(4) {
        let a = q[3] as u32;
        for c in &mut q[..3] {
            *c = ((*c as u32 * a + 127) / 255) as u8;
        }
    }
}

/// Applies the legacy AND mask when a color icon has an all-zero alpha channel.
fn apply_legacy_mask(color: &mut Pixels, mask: &Pixels) -> bool {
    if mask.w != color.w || mask.h < color.h {
        return false;
    }
    for (q, m) in color.bgra.chunks_exact_mut(4).zip(mask.bgra.chunks_exact(4)) {
        q[3] = if m[0] == 0 { 255 } else { 0 };
    }
    true
}

/// Decodes a monochrome icon whose `hbmMask` packs AND (top half) and XOR (bottom half) masks.
fn decode_monochrome(mask: &Pixels) -> Option<Pixels> {
    if mask.w == 0 || mask.w > MAX_ICON_DIM || mask.h < 2 || mask.h % 2 != 0 {
        return None;
    }
    let h = mask.h / 2;
    if h > MAX_ICON_DIM {
        return None;
    }
    let count = (mask.w as usize).checked_mul(h as usize)?;
    let half_bytes = count.checked_mul(4)?;
    if mask.bgra.len() < half_bytes.checked_mul(2)? {
        return None;
    }
    let (and_half, xor_half) = mask.bgra.split_at(half_bytes);
    let mut bgra = Vec::with_capacity(half_bytes);
    for (and_px, xor_px) in and_half.chunks_exact(4).zip(xor_half.chunks_exact(4)) {
        let and_on = and_px[0] != 0;
        let xor_on = xor_px[0] != 0;
        let pixel = match (and_on, xor_on) {
            (false, false) => [0, 0, 0, 255],
            (false, true) => [255, 255, 255, 255],
            (true, false) => [0, 0, 0, 0],
            // Monochrome XOR-invert pixels have no screen blend target here; keep them visible.
            (true, true) => [255, 255, 255, 255],
        };
        bgra.extend_from_slice(&pixel);
    }
    Some(Pixels { w: mask.w, h, bgra })
}

/// Converts a Win32 `HICON` into premultiplied BGRA pixels. Does not destroy `icon`.
pub fn from_hicon(icon: HICON) -> Option<Pixels> {
    if icon.is_invalid() {
        return None;
    }
    let mut info = ICONINFO::default();
    unsafe { GetIconInfo(icon, &mut info).ok()? };
    let color_bmp = OwnedBitmap(info.hbmColor);
    let mask_bmp = OwnedBitmap(info.hbmMask);

    if color_bmp.0.is_invalid() {
        // Monochrome icon: `hbmMask` has double height (AND mask on top, XOR mask on bottom).
        let mask = from_hbitmap(mask_bmp.0, MAX_ICON_DIM, MAX_ICON_DIM * 2)?;
        return decode_monochrome(&mask);
    }

    let mut pixels = from_hbitmap(color_bmp.0, MAX_ICON_DIM, MAX_ICON_DIM)?;
    if pixels.bgra.chunks_exact(4).all(|q| q[3] == 0) {
        // Legacy icon without an alpha channel: derive transparency from the AND mask.
        let mask = from_hbitmap(mask_bmp.0, MAX_ICON_DIM, MAX_ICON_DIM * 2)?;
        if !apply_legacy_mask(&mut pixels, &mask) {
            return None;
        }
    }
    premultiply(&mut pixels);
    Some(pixels)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn legacy_mask_restores_alpha_and_premultiplies() {
        let mut color = Pixels {
            w: 2,
            h: 1,
            bgra: vec![10, 20, 30, 0, 200, 100, 50, 0],
        };
        let mask = Pixels {
            w: 2,
            h: 1,
            bgra: vec![0, 0, 0, 0, 255, 255, 255, 0],
        };
        assert!(apply_legacy_mask(&mut color, &mask));
        premultiply(&mut color);
        assert_eq!(color.bgra, vec![10, 20, 30, 255, 0, 0, 0, 0]);
    }

    #[test]
    fn monochrome_decodes_and_xor_halves() {
        let mask = Pixels {
            w: 2,
            h: 2,
            bgra: vec![
                // AND row: opaque, transparent
                0, 0, 0, 0, 255, 255, 255, 0,
                // XOR row: white, transparent
                255, 255, 255, 0, 0, 0, 0, 0,
            ],
        };
        let out = decode_monochrome(&mask).unwrap();
        assert_eq!((out.w, out.h), (2, 1));
        assert_eq!(out.bgra, vec![255, 255, 255, 255, 0, 0, 0, 0]);
    }

    #[test]
    fn abnormal_monochrome_dimensions_are_rejected() {
        assert!(decode_monochrome(&Pixels { w: 2, h: 3, bgra: vec![0; 24] }).is_none());
        assert!(decode_monochrome(&Pixels { w: MAX_ICON_DIM + 1, h: 2, bgra: vec![] }).is_none());
    }
}
