//! Dock context menus use the same live Smooth glass as the panel. The Win32
//! host draws its existing premultiplied BGRA rows into one retained layer.
use super::{guard, Host};
use smooth_compose::{Backdrop, Bitmap, Glass, GlassStyle, Layer, Shape};
use smooth_shapes::{color::{rgb, Palette}, rect};
use windows::{core::Result, Win32::Foundation::{E_INVALIDARG, HWND}};
use windows_numerics::Vector3;

pub struct Popup {
    rows: Layer,
    _glass: Glass,
    _host: Host,
    width: u32,
    height: u32,
}

impl Popup {
    fn new(hwnd: HWND, width: u32, height: u32, margin: u32, scale: f32, accent: u32) -> Result<Self> {
        if width == 0 || height == 0 || width > 16384 || height > 16384 || !(scale > 0. && scale.is_finite()) {
            return Err(E_INVALIDARG.into());
        }
        let host = Host::new(hwnd)?;
        let gfx = &host.device.gfx;
        let (x, w, h) = (margin as f32, width as f32, height as f32);
        let glass = Glass::new(gfx, (w + 2. * x, h + 2. * x))?;
        let style = GlassStyle::new(gfx, Backdrop::Live, scale, super::shadow_strength(true))?;
        glass.style(&style, &Palette::new(true, rgb(accent), 0.62))?;
        glass.move_to(Shape { rect: rect(x, x, w, h), radius: 10. * scale }, None)?;
        let rows = gfx.layer()?;
        rows.visual.SetOffset(Vector3 { X: x, Y: x, Z: 0. })?;
        glass.content.Children()?.InsertAtTop(&rows.visual)?;
        host.root.Children()?.InsertAtTop(&glass.root)?;
        glass.show()?;
        Ok(Self { rows, _glass: glass, _host: host, width, height })
    }
}

#[no_mangle]
pub extern "C" fn hd_popup_create(hwnd: isize, width: u32, height: u32, margin: u32,
                                  scale: f32, accent: u32, out: &mut *mut Popup) -> i32 {
    guard(|| {
        *out = Box::into_raw(Box::new(Popup::new(HWND(hwnd as _), width, height, margin, scale, accent)?));
        Ok(())
    })
}

#[no_mangle]
pub unsafe extern "C" fn hd_popup_draw(popup: &Popup, pixels: *const u8, len: usize) -> i32 {
    guard(|| {
        let (w, h) = (popup.width, popup.height);
        if pixels.is_null() || len != (w * h * 4) as usize { return Err(E_INVALIDARG.into()); }
        // SAFETY: the C++ owner keeps the tightly packed GDI+ buffer valid for this call.
        let image = Bitmap::new(w, h, unsafe { std::slice::from_raw_parts(pixels, len) }.to_vec());
        popup.rows.paint(w as f32, h as f32, 1., |p| p.image(&image, p.area(), 0., 1.))
    })
}

#[no_mangle]
pub unsafe extern "C" fn hd_popup_destroy(popup: *mut Popup) {
    if !popup.is_null() {
        let _ = guard(|| { drop(unsafe { Box::from_raw(popup) }); Ok(()) });
    }
}
