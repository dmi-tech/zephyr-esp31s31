import type { ComponentChildren } from "preact";
import { UI_RULES, cn } from "../ui/ui-rules";

export const BOARD_CLASS = cn(
  UI_RULES.layout.section,
  "rounded-2xl p-5 md:p-6 flex flex-col gap-4",
);

export const SECTION_CLASS = cn(
  UI_RULES.card.base,
  "rounded-xl border border-gray-200",
);

export const inputClass =
  "w-full rounded-lg border border-gray-300 px-3 py-2 text-sm text-gray-700 focus:border-primary focus:outline-none";

export const selectClass = inputClass;

export const Field = ({
  label,
  children,
}: {
  label: string;
  children?: ComponentChildren;
}) => (
  <div class="flex flex-col gap-2">
    <label class="text-xs font-semibold uppercase tracking-wide text-gray-500">
      {label}
    </label>
    {children}
  </div>
);

export const SectionCard = ({
  title,
  badge,
  children,
}: {
  title: string;
  badge?: string;
  children?: ComponentChildren;
}) => (
  <section class={SECTION_CLASS}>
    <div class="mb-4 flex items-center gap-3">
      <h3 class="text-base font-semibold text-gray-900">{title}</h3>
      {badge ? (
        <span class="ml-auto rounded-full bg-green-50 px-3 py-1 text-xs font-semibold text-green-700">
          {badge}
        </span>
      ) : null}
    </div>
    {children}
  </section>
);

export const KeyValue = ({
  label,
  value,
}: {
  label: string;
  value: string;
}) => (
  <div class="flex items-center justify-between border-b border-dashed border-gray-200 py-2 text-sm last:border-b-0">
    <span class="text-gray-500">{label}</span>
    <span class="font-medium text-gray-900">{value}</span>
  </div>
);

export const BoardHeader = ({
  icon,
  title,
  subtitle,
  status,
}: {
  icon: string;
  title: string;
  subtitle: string;
  status: string;
}) => (
  <div class="-mx-4 -mt-4 rounded-t-2xl border-b border-gray-200 bg-gray-50 px-4 py-4 md:-mx-5 md:-mt-5 md:px-5">
    <div class="flex items-start justify-between gap-4">
      <div class="flex min-w-0 flex-1 items-start gap-3">
        <div class="flex h-10 w-10 shrink-0 items-center justify-center rounded-lg bg-white text-base text-gray-700 shadow-sm">
          {icon}
        </div>
        <div class="min-w-0 flex-1">
          <div class="text-lg font-semibold text-gray-900">{title}</div>
          <div class="mt-1 text-sm text-gray-500">{subtitle}</div>
        </div>
      </div>
      <span class="shrink-0 text-xs font-semibold text-green-700">
        {status}
      </span>
    </div>
  </div>
);

export const SectionActions = ({
  onReset,
  onSave,
  isSaving,
  isLoading,
}: {
  onReset: () => void;
  onSave: () => void;
  isSaving: boolean;
  isLoading: boolean;
}) => (
  <div class="mt-4 flex justify-end gap-3 border-t border-gray-200 pt-4">
    <button
      class="rounded-xl bg-gray-100 px-4 py-2.5 text-sm font-semibold text-gray-700 hover:bg-gray-200"
      onClick={onReset}
    >
      Reset
    </button>
    <button
      class="rounded-xl bg-primary px-4 py-2.5 text-sm font-semibold text-white hover:bg-primary-hover disabled:opacity-60"
      onClick={onSave}
      disabled={isSaving || isLoading}
    >
      {isSaving ? "Saving..." : "Apply Configuration"}
    </button>
  </div>
);

export const LayoutGrid = ({ children }: { children?: ComponentChildren }) => (
  <div class="grid grid-cols-1 gap-4 lg:grid-cols-2 xl:grid-cols-3">
    {children}
  </div>
);

export type UpdateSectionField = (
  group: "mini_base" | "mini_system" | "mqtt_bridge",
  section: string,
  field: string,
  value: unknown,
) => void;
