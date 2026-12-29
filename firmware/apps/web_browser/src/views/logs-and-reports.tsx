import { useState } from "preact/hooks";
import { LOG_LEVELS, type LogLevel } from "../constants/device-constants";
import { useIsMobile } from "../utils/useMediaQuery";
import { UI_RULES } from "../ui/ui-rules";
import { useBoardStatus } from "../utils/useBoardStatus";
import { DiagnosticNotice } from "../components/DiagnosticNotice";

interface LogsAndReportsProps {
  sidebarExpanded?: boolean;
}

const LogsAndReports = ({ sidebarExpanded = false }: LogsAndReportsProps) => {
  const [logLevel, setLogLevel] = useState<LogLevel>("WARN");
  const [selectedDate, setSelectedDate] = useState<string>(
    new Date().toISOString().split("T")[0],
  );
  const isMobile = useIsMobile();
  const boardAccess = useBoardStatus();

  const handleLogLevelChange = (e: Event) => {
    const target = e.target as HTMLSelectElement;
    setLogLevel(target.value as LogLevel);
  };

  const handleDateChange = (e: Event) => {
    const target = e.target as HTMLInputElement;
    setSelectedDate(target.value);
  };

  if (boardAccess.loading || boardAccess.error || boardAccess.readOnly) {
    return (
      <DiagnosticNotice title="Logs & Reports" sidebarExpanded={sidebarExpanded}
        message={boardAccess.loading ? "Checking device capabilities..." :
          (boardAccess.error || "Log configuration and downloadable logs are unavailable on this read-only dashboard.")}>
        <p>Use OTAFleet Console for available device-side OTA evidence.</p>
        <button type="button" disabled class={UI_RULES.button.primary}>Update</button>
        <button type="button" disabled class={UI_RULES.button.primary}>Download Heatmap Logs</button>
      </DiagnosticNotice>
    );
  }

  return (
    <div class="flex flex-col w-full h-full relative">
      {/* PAGE HEADER */}
      <div
        class={`bg-white border-b border-gray-300 w-full h-20 flex items-center ${sidebarExpanded ? UI_RULES.header.paddingExpanded : UI_RULES.header.paddingCollapsed}`}
      >
        <h1 class="w-full px-4 text-center text-xl font-semibold text-gray-900 md:px-6 md:!text-left">
          Logs & Reports
        </h1>
      </div>

      {/* PAGE CONTENT */}
      <div
        class={`flex w-full flex-1 bg-[#f0f0f0] ${isMobile ? "flex-col p-4 pb-24" : "p-8"}`}
      >
        {/* Left: Server Logs */}
        <div class={`flex-1 ${isMobile ? "" : "pr-4"}`}>
          <section class={UI_RULES.layout.section}>
            <h2 class={UI_RULES.layout.sectionHeader}>Server Logs</h2>

            <div class={UI_RULES.form.fieldContainer}>
              <label class={UI_RULES.text.label}>Log Level</label>
              <select
                value={logLevel}
                onChange={handleLogLevelChange}
                class="w-full px-3 py-2 border border-gray-300 rounded-lg bg-white text-gray-700 focus:outline-none focus:border-primary transition-colors"
              >
                {LOG_LEVELS.map((level) => (
                  <option key={level} value={level}>
                    {level}
                  </option>
                ))}
              </select>
            </div>

            <div class="flex justify-center mt-6">
              <button class={`${UI_RULES.button.primary} w-auto px-6 py-2`}>
                Update
              </button>
            </div>
          </section>
        </div>

        {/* Right: Heatmap Logs */}
        <div class={`flex-1 ${isMobile ? "mt-4" : "pl-4"}`}>
          <section class={UI_RULES.layout.section}>
            <h2 class={UI_RULES.layout.sectionHeader}>Heatmap Logs</h2>

            <div class={UI_RULES.form.fieldContainer}>
              <label class={UI_RULES.text.label}>Select Date</label>
              <input
                type="date"
                value={selectedDate}
                onChange={handleDateChange}
                class="w-full px-3 py-2 border border-gray-300 rounded-lg bg-white text-gray-700 focus:outline-none focus:border-primary transition-colors"
              />
            </div>

            <div class="flex justify-center mt-6">
              <button class={`${UI_RULES.button.primary} w-auto px-6 py-2`}>
                Download Heatmap Logs
              </button>
            </div>
          </section>
        </div>
      </div>

      {/* MOBILE FOOTER BUTTONS - OVERLAY */}
      {isMobile && (
        <div class="fixed bottom-0 left-0 right-0 h-20 flex items-center justify-between px-4 bg-gradient-to-t from-black/20 to-transparent pointer-events-none">
          {/* <button class="w-12 h-12 rounded-lg bg-gray-800 text-white flex items-center justify-center pointer-events-auto hover:bg-gray-700 transition-colors">
            <span class="text-xl">☰</span>
          </button> */}
          <button class="w-12 h-12 rounded-full bg-gray-800 text-white flex items-center justify-center pointer-events-auto hover:bg-gray-700 transition-colors">
            <span class="text-lg">ℹ</span>
          </button>
        </div>
      )}
    </div>
  );
};

export default LogsAndReports;
