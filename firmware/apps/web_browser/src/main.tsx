import { render } from "preact";
import { App } from "./app";
import "./index.css";
import { LOGO } from "./constants/logo.base64";

const link =
  (document.querySelector("link[rel='icon']") as HTMLLinkElement) ||
  (document.createElement("link") as HTMLLinkElement);
link.type = "image/svg+xml";
link.rel = "icon";
// link.href = LOGO;
document.getElementsByTagName("head")[0].appendChild(link as HTMLLinkElement);

render(<App />, document.getElementById("app")!);
