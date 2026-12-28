void handlePortalConnect() {
  String ns = server.arg("ssid");
  String np = server.arg("password");
  String nu = normalizeApiUrl(server.arg("url"));
  String nk = server.arg("key");
  ns.trim();
  nk.trim();

  StaticJsonDocument<192> doc;
  if (nu.length() && (!nu.startsWith("https://") || nu.indexOf('?') >= 0 || nu.indexOf(' ') >= 0)) {
    doc["success"] = false;
    doc["message"] = "API URL must be https:// base URL (no ? or spaces)";
    String r; serializeJson(doc, r); server.send(200, "application/json", r);
    return;
  }

  if (nu.length() || nk.length()) {
    if (!saveApiConfig(nu, nk)) {
      doc["success"] = false;
      doc["message"] = "Could not save API settings (SD write error)";
      String r; serializeJson(doc, r); server.send(200, "application/json", r);
      return;
    }
  }

  if (ns.length() == 0 && ssid.length() == 0) {
    doc["success"] = false;
    doc["message"] = "SSID empty";
    String r; serializeJson(doc, r); server.send(200, "application/json", r);
    return;
  }

  if (ns.length() == 0) {
    doc["success"] = true;
    doc["message"] = "API saved! Restarting...";
    String r; serializeJson(doc, r); server.send(200, "application/json", r);
    for (int i = 0; i < 10; i++) { server.handleClient(); delay(100); }
    ESP.restart();
    return;
  }

  ssid = ns;
  password = np;
  saveWiFiConfig(ns.c_str(), np.c_str());
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(CAPTIVE_PORTAL_SSID, apPassword.c_str());
  WiFi.begin(ns.c_str(), np.c_str());
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 30) { delay(500); tries++; }

  if (WiFi.status() == WL_CONNECTED) {
    doc["success"] = true;
    doc["message"] = "Connected! Restarting...";
    String r; serializeJson(doc, r); server.send(200, "application/json", r);
    for (int i = 0; i < 10; i++) { server.handleClient(); delay(100); }
    displayMessage("WiFi Saved!", "Restarting...", false);
    sndWiFiConnected(); ledWiFiConnected();
    delay(800);
    ESP.restart();
    return;
  }

  doc["success"] = false;
  doc["message"] = "API/WiFi saved, but couldn't connect. Check password & restart.";
  WiFi.mode(WIFI_AP);
  WiFi.softAP(CAPTIVE_PORTAL_SSID, apPassword.c_str());
  sndError(); ledUploadFail();
  String r; serializeJson(doc, r); server.send(200, "application/json", r);
}
