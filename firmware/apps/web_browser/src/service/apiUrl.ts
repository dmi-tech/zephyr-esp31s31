export const apiUrl = (path: string): string => path;

export const webSocketUrl = (path: string): string => {
  const protocol = window.location.protocol === "https:" ? "wss:" : "ws:";
  return `${protocol}//${window.location.host}${path}`;
};
