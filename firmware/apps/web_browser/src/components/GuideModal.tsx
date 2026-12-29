import { X } from "lucide-preact";

interface GuideModalProps {
  currentStep: number;
  onClose: () => void;
  onNext: () => void;
}
const STEPS = [
  {
    title: "Dashboard",
    description:
      "Review live values reported by this device. Unavailable means the firmware has no verified hardware producer for that metric.",
  },
  {
    title: "Connected Device",
    description:
      "Inspect network state. Wi-Fi credentials are accepted only when the active firmware exposes its protected setup workflow.",
  },
  {
    title: "Device Configuration",
    description:
      "Edit only controls enabled by the device. Disabled controls are unsupported by the active firmware and are never simulated.",
  },
  {
    title: "Gateway Configuration",
    description:
      "Review device and transport settings before saving. A failed capability check keeps mutation actions disabled.",
  },
  {
    title: "Firmware Update",
    description:
      "Publish and deploy signed firmware through OTAFleet Console. This embedded page does not pretend to perform an OTA update.",
  },
  {
    title: "Logs and About",
    description:
      "Use Logs for available diagnostics and About for the version reported by the device. Missing evidence is shown as unavailable.",
  },
] as const;

export default function GuideModal({
  currentStep,
  onClose,
  onNext,
}: GuideModalProps) {
  const stepIndex = Math.min(Math.max(currentStep, 1), STEPS.length) - 1;
  const step = STEPS[stepIndex];
  const isLast = stepIndex === STEPS.length - 1;

  return (
    <div
      class="fixed inset-0 z-[100] flex items-end bg-black/50 p-4"
      role="presentation"
      onClick={onClose}
    >
      <section
        class="w-full rounded-2xl bg-white p-5 text-gray-900 shadow-2xl"
        role="dialog"
        aria-modal="true"
        aria-labelledby="guide-title"
        onClick={(event) => event.stopPropagation()}
      >
        <div class="mb-4 flex items-start justify-between gap-4">
          <div>
            <p class="text-sm font-semibold text-primary">
              Step {stepIndex + 1} of {STEPS.length}
            </p>
            <h2 id="guide-title" class="mt-1 text-xl font-bold">
              {step.title}
            </h2>
          </div>
          <button
            type="button"
            class="rounded-lg p-2 hover:bg-gray-100"
            aria-label="Close help"
            onClick={onClose}
          >
            <X size={22} />
          </button>
        </div>
        <p class="leading-6 text-gray-700">{step.description}</p>
        <div class="mt-6 flex justify-end gap-3">
          <button
            type="button"
            class="rounded-lg border border-gray-300 px-4 py-2 font-semibold"
            onClick={onClose}
          >
            Close
          </button>
          <button
            type="button"
            class="rounded-lg bg-primary px-4 py-2 font-semibold text-white"
            onClick={onNext}
          >
            {isLast ? "Done" : "Next"}
          </button>
        </div>
      </section>
    </div>
  );
}
