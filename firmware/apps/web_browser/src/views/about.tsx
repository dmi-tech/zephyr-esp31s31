import { useIsMobile } from "../utils/useMediaQuery";
import { UI_RULES } from "../ui/ui-rules";
import { InfoIcon } from "../components/icons";
import { useBoardStatus } from "../utils/useBoardStatus";

interface AboutProps {
  sidebarExpanded?: boolean;
}

export const About = ({ sidebarExpanded = false }: AboutProps) => {
  const isMobile = useIsMobile();
  const boardAccess = useBoardStatus();
  const reportedVersion = boardAccess.status?.firmware_version || boardAccess.status?.version;

  return (
    <div class="flex flex-col w-full h-full">
      {/* PAGE HEADER */}
      <div
        class={`${UI_RULES.header.base} ${UI_RULES.header.height} flex items-center ${sidebarExpanded ? UI_RULES.header.paddingExpanded : UI_RULES.header.paddingCollapsed}`}
      >
        <h1
          class={`w-full px-4 text-center md:px-6 md:!text-left ${UI_RULES.text.heading3}`}
        >
          About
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
                  <InfoIcon />
                </div>
              </div>
              <h2>Application Information</h2>
            </div>

            <div class={`space-y-6`}>
              {/* Version Status */}
              <div class="flex items-start gap-3">
                <div
                  class="p-2 bg-gray-100 rounded-full flex-shrink-0"
                >
                  <svg
                    class="w-5 h-5 text-gray-600"
                    fill="currentColor"
                    viewBox="0 0 20 20"
                  >
                    <path
                      fill-rule="evenodd"
                      d="M10 18a8 8 0 100-16 8 8 0 000 16zm3.707-9.293a1 1 0 00-1.414-1.414L9 10.586 7.707 9.293a1 1 0 00-1.414 1.414l2 2a1 1 0 001.414 0l4-4z"
                      clip-rule="evenodd"
                    />
                  </svg>
                </div>
                <div>
                  <p class={UI_RULES.text.label}>
                    Reported firmware version
                  </p>
                  <p class={UI_RULES.text.mutedSmall}>
                    {boardAccess.loading ? "Loading..." : (reportedVersion || "Unavailable")}
                  </p>
                </div>
              </div>

              {/* Divider */}
              <div class={UI_RULES.layout.divider}></div>

              {/* Contact Section */}
              <div>
                <h3 class={UI_RULES.text.sectionTitle}>Contact</h3>
                <div class="space-y-3 mt-4">
                  <div class="flex items-baseline gap-3">
                    <span class="font-medium text-gray-700 min-w-20">
                      Email:
                    </span>
                    <a
                      href="mailto:dmi.vn@gmail.com"
                      class="text-primary hover:underline break-all"
                    >
                      dmi.vn@gmail.com
                    </a>
                  </div>
                  <div class="flex items-baseline gap-3">
                    <span class="font-medium text-gray-700 min-w-20">
                      Website:
                    </span>
                    <a
                      href="https://dmi.vn"
                      target="_blank"
                      rel="noreferrer"
                      class="text-primary hover:underline break-all"
                    >
                      https://dmi.vn
                    </a>
                  </div>
                </div>
              </div>
            </div>
          </section>
        </div>
      </div>
    </div>
  );
};
