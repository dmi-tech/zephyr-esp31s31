const primary = "#32353f";

module.exports = {
  content: ["./index.html", "./src/**/*.{js,ts,jsx,tsx}"],   // <--- thêm lại dòng này
  theme: {
    extend: {
      colors: {
        primary,
        "primary-dark": "#13193E",
        "primary-darker": "#0E1330",
        "primary-light": "#2D3A76",
        "primary-lighter": "#4552A3",
        "primary-hover": "#3d4049",
        "primary-active": "#3d4049",
        "primary-text-active": "#22c55e"
      },
    },
  },
  daisyui: {
    themes: [
      {
        custom: {
          primary,
          "primary-focus": "#3d4049",
          "primary-content": "#ffffff",
          secondary: "#2D3A76",
          accent: "#4552A3",
        },
      },
    ],
  },
  plugins: [require("daisyui")],
};
