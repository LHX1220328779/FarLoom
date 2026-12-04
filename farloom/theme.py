"""Lightweight native theme tokens; no media surfaces or background sampling."""

GUTTER = 20
SECTION_GAP = 20
CONTROL_GAP = 8

CSS = b"""
@define-color fl_edge mix(@theme_fg_color, @theme_bg_color, 0.85);
@define-color fl_quiet mix(@theme_fg_color, @theme_bg_color, 0.28);
@define-color fl_accent #006962;
@define-color fl_on_accent #ffffff;
@define-color fl_accent_dark #92dfc7;
@define-color fl_on_accent_dark #12372f;

.farloom-window { background-color: @theme_bg_color; }
headerbar.fl-nav {
  min-height: 36px;
  padding: 4px 10px;
  background-image: linear-gradient(to bottom,
    mix(@theme_base_color, @theme_bg_color, 0.16), @theme_bg_color);
  box-shadow: 0 1px 0 alpha(@theme_fg_color, 0.04);
  border-bottom: 1px solid @fl_edge;
}
headerbar.fl-nav .title { font-weight: 600; }
.farloom-window .fl-quiet { color: @fl_quiet; }
.fl-standard-contrast .fl-sidebar,
.fl-standard-contrast .fl-sidebar viewport {
  background-color: mix(@theme_bg_color, @theme_base_color, 0.32);
}
.farloom-window .fl-sidebar { border-right: 1px solid @fl_edge; }
.farloom-window .fl-sources { background-color: transparent; }
.farloom-window .fl-sources row { border-radius: 8px; margin-bottom: 4px; }
.fl-standard-contrast .fl-sources row:hover:not(:selected) { background-color: alpha(@theme_fg_color, 0.065); }
.fl-standard-contrast .fl-sources row:selected {
  background-color: mix(@theme_bg_color, @fl_accent, 0.14);
  color: @theme_fg_color;
}
.fl-standard-contrast.fl-dark .fl-sources row:selected { background-color: mix(@theme_bg_color, @fl_accent_dark, 0.19); }
.fl-standard-contrast .fl-sources row:active { box-shadow: inset 0 0 0 2px @fl_accent; }
.fl-standard-contrast .fl-sources row:selected button image { color: @theme_fg_color; }
.fl-high-contrast .fl-sources row:selected .fl-quiet { color: @theme_selected_fg_color; }
.farloom-window .fl-sources .fl-tile { padding: 7px; border-radius: 8px; }
.farloom-window .fl-group {
  background-color: @theme_base_color;
  border: 1px solid @fl_edge;
  border-radius: 8px;
}
.farloom-window .fl-group row {
  border-radius: 7px;
  border-bottom: 1px solid @fl_edge;
}
.farloom-window .fl-group row:last-child { border-bottom-color: transparent; }
.fl-standard-contrast .fl-group row:hover:not(:disabled) {
  background-color: alpha(@theme_fg_color, 0.055);
}
.farloom-window .fl-tile {
  padding: 10px;
  border-radius: 10px;
  color: @theme_fg_color;
  background-color: alpha(@theme_fg_color, 0.075);
}
.fl-standard-contrast.farloom-window .fl-tile { color: #c2f6df; background-color: #244139; }
.farloom-window button.fl-control {
  min-height: 28px;
  padding: 5px 12px;
  border-radius: 8px;
}
.farloom-window headerbar.fl-nav button.fl-control:not(.fl-icon) {
  padding-left: 8px;
  padding-right: 8px;
}
.farloom-window headerbar.fl-nav button.fl-icon { padding-top: 5px; padding-bottom: 5px; }
.farloom-window button.fl-icon {
  min-width: 28px;
  min-height: 28px;
  padding: 6px;
  border-radius: 20px;
}
.farloom-window button.fl-primary { min-height: 34px; padding: 6px 16px; }
.fl-standard-contrast button.flat:hover:not(:disabled) {
  background-color: alpha(@theme_fg_color, 0.075);
}
.fl-standard-contrast .fl-group row:active:not(:disabled),
.fl-standard-contrast button.flat:active:not(:disabled) {
  background-color: alpha(@theme_fg_color, 0.14);
}
.farloom-window .fl-form entry, .farloom-window .fl-form combobox button {
  min-height: 28px;
  border-radius: 10px;
}
.farloom-window .fl-actions { padding: 0; }
.farloom-window .fl-actions flowboxchild { padding: 0; }
.farloom-window .fl-section-heading { font-weight: 600; }
.fl-high-contrast .fl-quiet { color: @theme_fg_color; }
.fl-high-contrast .fl-group { border-color: @theme_fg_color; }
.fl-high-contrast .fl-group row.activatable:active:not(:disabled) {
  box-shadow: inset 0 0 0 2px currentColor;
}
.fl-standard-contrast button:focus, .fl-standard-contrast row:focus,
.fl-standard-contrast entry:focus {
  outline: 2px solid @theme_selected_bg_color;
  outline-offset: -2px;
}
.fl-standard-contrast button.suggested-action:not(:disabled) {
  color: @fl_on_accent;
  background-image: none;
  background-color: @fl_accent;
  border-color: shade(@fl_accent, 0.85);
  box-shadow: none;
  text-shadow: none;
  -gtk-icon-shadow: none;
  outline-color: @fl_on_accent;
  outline-offset: -4px;
}
.fl-standard-contrast button.suggested-action:hover:not(:disabled) {
  background-color: shade(@fl_accent, 0.93);
}
.fl-standard-contrast button.suggested-action:active:not(:disabled) {
  background-color: shade(@fl_accent, 0.84);
}
.fl-standard-contrast.fl-dark button.suggested-action:not(:disabled) {
  color: @fl_on_accent_dark;
  background-color: @fl_accent_dark;
  border-color: shade(@fl_accent_dark, 0.85);
  outline-color: @fl_on_accent_dark;
}
.fl-standard-contrast.fl-dark button.suggested-action:hover:not(:disabled) {
  background-color: shade(@fl_accent_dark, 1.08);
}
.fl-standard-contrast.fl-dark button.suggested-action:active:not(:disabled) {
  background-color: shade(@fl_accent_dark, 0.90);
}
"""
