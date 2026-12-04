.pragma library

const paths = Object.freeze({
    grid: "M3 4h7v7H3z M14 4h7v4h-7z M14 12h7v8h-7z M3 15h7v5H3z",
    devices: "M4 5h13q1 0 1 1v8H3V6q0-1 1-1z M5 19h9 M8 15v4 M17 11h4v9h-4z",
    display: "M4 4h16q1 0 1 1v12H3V5q0-1 1-1z M3 14h18 M9 21h6 M12 17v4",
    sliders: "M3 6h6 M13 6h8 M3 12h12 M19 12h2 M3 18h2 M9 18h12 M9 3.8v4.4h4V3.8z M15 9.8v4.4h4V9.8z M5 15.8v4.4h4v-4.4z",
    palette: "M12 3a9 9 0 1 0 0 18c2.3 0 2.8-1.4 1.7-2.9-1.1-1.6-.3-2.9 1.6-2.9H17c2.8 0 4-1.6 4-4.2C21 6.8 16.3 3 12 3z M6.7 10.7h.1 M10 7.2h.1 M14.8 7.1h.1 M17.8 10.5h.1",
    arrow: "M5 12h14 M13 6l6 6-6 6", chevron: "M9 5l7 7-7 7",
    back: "M19 12H5 M11 6l-6 6 6 6", plus: "M12 5v14 M5 12h14",
    northeast: "M6 18 18 6 M7 6h11v11", check: "m5 12 4.2 4.3L19 6.7",
    close: "M6 6l12 12 M18 6 6 18", refresh: "M20 9a8 8 0 1 0 .3 5 M20 4v5h-5",
    help: "M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0z M9.1 9a3 3 0 0 1 5.8.7c0 2.3-3 2.4-3 4.5 M12 17.2h.1",
    moon: "M20 14.5A8.8 8.8 0 0 1 9.5 3 9.2 9.2 0 1 0 20 14.5z",
    layers: "m12 3 10 5-10 5L2 8z M3.5 12.5 12 17l8.5-4.5 M3.5 16.5 12 21l8.5-4.5",
    motion: "M2 13h4l3-8 4 14 3-9 2 3h4",
    contrast: "M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0z M12 3v18 M15 5v14 M18 7v10",
    link: "m9 15 6-6 M8.5 17.5 7 19a3.6 3.6 0 0 1-5-5l5-5a3.6 3.6 0 0 1 5.2.1 M15.5 6.5 17 5a3.6 3.6 0 0 1 5 5l-5 5a3.6 3.6 0 0 1-5.2-.1",
    shield: "m12 2 8 3v6c0 4.6-3.6 8.4-8 11-4.4-2.6-8-6.4-8-11V5z M8 12l3 3 5-6",
    stack: "M3 4h18v6H3z M3 14h18v6H3z M6 7h.2 M6 17h.2 M10 7h7 M10 17h7",
    spark: "m12 2 2.1 7.8L22 12l-7.9 2.2L12 22l-2.1-7.8L2 12l7.9-2.2z"
})

function strokeFor(name) {
    return Object.prototype.hasOwnProperty.call(paths, name) ? paths[name] : ""
}
