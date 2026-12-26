//! Match core/ui/smooth_motion.h. Only tune the underdamped part of the
//! original spring. Keep upstream durations, angular frequency and reduced motion.
use smooth_motion::{Motion as Smooth, Spring, Style};

#[derive(Clone, Copy)]
pub struct Motion {
    upstream: Smooth,
    gentle: bool,
}
impl Motion {
    pub fn new(reduced: bool, level: u32) -> Self {
        let style = if level == 0 { Style::Calm } else { Style::Springy };
        Self { upstream: Smooth { style, reduced, ..Default::default() }, gentle: level == 1 }
    }
    fn tune(self, spring: Option<Spring>) -> Option<Spring> {
        spring.map(|mut s| {
            if self.gentle && s.zeta < 1. { s.zeta = (s.zeta + 1.) * 0.5; }
            s
        })
    }
    pub fn panel(self) -> Option<Spring> { self.tune(self.upstream.panel()) }
    pub fn follow(self) -> Option<Spring> { self.tune(self.upstream.follow()) }
    pub fn bounce(self) -> Option<Spring> { self.tune(self.upstream.bounce()) }
}
impl Default for Motion {
    fn default() -> Self { Self::new(false, 1) }
}
impl std::ops::Deref for Motion {
    type Target = Smooth;
    fn deref(&self) -> &Smooth { &self.upstream }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bounce_levels_keep_original_speed_and_respect_system_motion() {
        let levels = [0, 1, 2].map(|level| Motion::new(false, level));
        for spring in [Motion::panel, Motion::follow, Motion::bounce] {
            let [none, small, large] = levels.map(|m| spring(m).unwrap());
            assert_eq!(none.zeta, 1.);
            assert!(none.zeta > small.zeta && small.zeta > large.zeta);
            assert_eq!(none.omega, large.omega);
            assert_eq!(small.omega, large.omega);
            for level in 0..=2 { assert!(spring(Motion::new(true, level)).is_none()); }
        }
        assert_eq!(levels[2].panel(), Smooth::default().panel());
        assert_eq!(levels[1].retreat(), Smooth::default().retreat());
    }
}
