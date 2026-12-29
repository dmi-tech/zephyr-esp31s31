import { Fragment } from "preact";
import { useState } from "preact/hooks";
import { useIsMobile } from "../utils/useMediaQuery";
import { UI_RULES } from "../ui/ui-rules";
import { DownloadIcon } from "../components/icons";
import { useBoardStatus } from "../utils/useBoardStatus";
import { DiagnosticNotice } from "../components/DiagnosticNotice";

interface FirmwareUpdateProps {
  sidebarExpanded?: boolean;
}

const FirmwareUpdate = ({ sidebarExpanded = false }: FirmwareUpdateProps) => {
  const [firmwareFile, setFirmwareFile] = useState<File | null>(null);
  const [isDragging, setIsDragging] = useState(false);
  const isMobile = useIsMobile();
  const access = useBoardStatus();
  const currentVersion = access.status?.firmware_version || access.status?.version || "Unavailable";

  const handleFirmwareFileChange = (e: Event) => {
    const target = e.target as HTMLInputElement;
    setFirmwareFile(target.files?.[0] || null);
  };

  const handleDragOver = (e: Event) => {
    e.preventDefault();
    setIsDragging(true);
  };

  const handleDragLeave = (e: Event) => {
    e.preventDefault();
    setIsDragging(false);
  };

  const handleDrop = (e: DragEvent) => {
    e.preventDefault();
    setIsDragging(false);
    const file = e.dataTransfer?.files?.[0];
    if (file && file.name.endsWith(".bin")) {
      setFirmwareFile(file);
    }
  };

  if (access.loading || access.error || access.readOnly ||
      access.status?.capabilities?.firmware_update === "otafleet-console") {
    return <DiagnosticNotice title="Firmware Update" sidebarExpanded={sidebarExpanded}
      message={access.loading ? "Checking device capabilities..." : access.error || "Read-only dashboard: firmware updates are managed by OTAFleet Console."}>
      {!access.loading && !access.error && <>
        <p>Current version: <strong>{currentVersion}</strong></p>
        <p>Select this device and a compatible signed artifact in OTAFleet Console to start OTA. Installation and rollback results are reported there by the board.</p>
        <p>This page does not upload or install firmware.</p>
      </>}
    </DiagnosticNotice>;
  }

  return (
    <div class="flex flex-col w-full h-full">
      {/* PAGE HEADER */}
      <div
        class={`${UI_RULES.header.base} ${UI_RULES.header.height} flex items-center ${sidebarExpanded ? UI_RULES.header.paddingExpanded : UI_RULES.header.paddingCollapsed}`}
      >
        <h1
          class={`w-full px-4 text-center md:px-6 md:!text-left ${UI_RULES.text.heading3}`}
        >
          Firmware Update
        </h1>
      </div>

      {/* PAGE CONTENT */}
      <div
        class={`flex w-full flex-1 ${UI_RULES.layout.pageWrapper} ${isMobile ? `items-start ${UI_RULES.layout.pageContentMobile}` : `items-center justify-center ${UI_RULES.layout.pageContent}`}`}
      >
        <div class={`w-full ${isMobile ? "max-w-full" : "max-w-4xl"}`}>
          <section class={UI_RULES.layout.section}>
            <div class={`${UI_RULES.layout.sectionHeader} text-center`}>
              <div class="flex items-center justify-center mb-6">
                <div class="bg-primary p-3 text-white rounded-full">
                  <DownloadIcon />
                </div>
              </div>
              <h2>Upload Firmware</h2>
            </div>

            <div class={`space-y-6`}>
              {/* Version Info */}
              <div class="space-y-3">
                <div class={UI_RULES.form.field}>
                  <span class={UI_RULES.text.label}>Current Version:</span>
                  <span class="font-medium">{currentVersion}</span>
                </div>
                <div class={UI_RULES.form.field}>
                  <span class={UI_RULES.text.label}>Primary Version:</span>
                  <span class="font-medium">Unavailable</span>
                </div>
                <div class={UI_RULES.form.field}>
                  <span class={UI_RULES.text.label}>Latest Version:</span>
                  <span class="font-medium">Unavailable</span>
                </div>
              </div>

              {/* File Upload */}
              <div>
                <label class={`mb-3 block ${UI_RULES.form.label}`}>
                  Firmware file
                </label>

                <input
                  id="firmware-file"
                  type="file"
                  class="hidden"
                  onChange={handleFirmwareFileChange}
                  accept=".bin"
                />

                <label
                  for="firmware-file"
                  onDragOver={handleDragOver}
                  onDragLeave={handleDragLeave}
                  onDrop={handleDrop}
                  class={`flex flex-col items-center justify-center gap-3 w-full px-6 py-8 border-2 border-dashed rounded-lg cursor-pointer transition-all ${
                    isDragging
                      ? `border-primary ${UI_RULES.colors.statusInfoBg}`
                      : firmwareFile
                        ? `${UI_RULES.colors.borderLight} ${UI_RULES.colors.statusSuccessBg}`
                        : `${UI_RULES.colors.borderLight} ${UI_RULES.colors.bgGray} hover:bg-gray-100`
                  }`}
                >
                  <svg
                    xmlns="http://www.w3.org/2000/svg"
                    class={`h-12 w-12 ${
                      firmwareFile ? UI_RULES.status.success : "text-gray-400"
                    }`}
                    fill="none"
                    viewBox="0 0 24 24"
                    stroke="currentColor"
                  >
                    <path
                      stroke-linecap="round"
                      stroke-linejoin="round"
                      stroke-width="2"
                      d="M7 16a4 4 0 01-.88-7.903A5 5 0 1115.9 6L16 6a5 5 0 011 9.9M15 13l-3-3m0 0l-3 3m3-3v12"
                    />
                  </svg>

                  <div class="text-center">
                    <p
                      class={`text-sm font-medium ${
                        firmwareFile
                          ? UI_RULES.status.success
                          : UI_RULES.text.body
                      }`}
                    >
                      {firmwareFile ? (
                        <span class="flex items-center gap-2 justify-center">
                          <svg
                            xmlns="http://www.w3.org/2000/svg"
                            class="h-5 w-5"
                            viewBox="0 0 20 20"
                            fill="currentColor"
                          >
                            <path
                              fill-rule="evenodd"
                              d="M10 18a8 8 0 100-16 8 8 0 000 16zm3.707-9.293a1 1 0 00-1.414-1.414L9 10.586 7.707 9.293a1 1 0 00-1.414 1.414l2 2a1 1 0 001.414 0l4-4z"
                              clip-rule="evenodd"
                            />
                          </svg>
                          {firmwareFile.name}
                        </span>
                      ) : (
                        <>
                          <span class="text-primary">Click to upload</span> or
                          drag and drop
                        </>
                      )}
                    </p>
                    <p class={UI_RULES.text.mutedSmall}>
                      Firmware files (.bin) only
                    </p>
                  </div>
                </label>

                {/* File Info */}
                {firmwareFile && (
                  <div
                    class={`mt-3 flex items-center justify-between p-3 ${UI_RULES.card.base}`}
                  >
                    <div class="flex items-center gap-3">
                      <div
                        class={`p-2 rounded ${UI_RULES.colors.statusInfoBg}`}
                      >
                        <svg
                          xmlns="http://www.w3.org/2000/svg"
                          class={`h-5 w-5 ${UI_RULES.status.info}`}
                          viewBox="0 0 20 20"
                          fill="currentColor"
                        >
                          <path
                            fill-rule="evenodd"
                            d="M4 4a2 2 0 012-2h4.586A2 2 0 0112 2.586L15.414 6A2 2 0 0116 7.414V16a2 2 0 01-2 2H6a2 2 0 01-2-2V4z"
                            clip-rule="evenodd"
                          />
                        </svg>
                      </div>
                      <div>
                        <p
                          class={`text-sm font-medium ${UI_RULES.text.textPrimary}`}
                        >
                          {firmwareFile.name}
                        </p>
                        <p class={UI_RULES.text.mutedSmall}>
                          {(firmwareFile.size / 1024).toFixed(2)} KB
                        </p>
                      </div>
                    </div>
                    <button
                      onClick={() => setFirmwareFile(null)}
                      class={UI_RULES.controlButton}
                    >
                      <svg
                        xmlns="http://www.w3.org/2000/svg"
                        class="h-5 w-5 text-gray-400 hover:text-red-500"
                        viewBox="0 0 20 20"
                        fill="currentColor"
                      >
                        <path
                          fill-rule="evenodd"
                          d="M4.293 4.293a1 1 0 011.414 0L10 8.586l4.293-4.293a1 1 0 111.414 1.414L11.414 10l4.293 4.293a1 1 0 01-1.414 1.414L10 11.414l-4.293 4.293a1 1 0 01-1.414-1.414L8.586 10 4.293 5.707a1 1 0 010-1.414z"
                          clip-rule="evenodd"
                        />
                      </svg>
                    </button>
                  </div>
                )}
              </div>

              {/* Upload Button */}
              <div class="flex justify-center mt-6">
                <button
                  disabled={!firmwareFile}
                  class={`w-auto px-6 py-3 font-medium rounded-lg transition-colors duration-200 touch-manipulation ${
                    firmwareFile
                      ? `${UI_RULES.button.primary}`
                      : UI_RULES.button.disabled
                  }`}
                >
                  Update Firmware
                </button>
              </div>
            </div>
          </section>
        </div>
      </div>
    </div>
  );
};

export default FirmwareUpdate;
