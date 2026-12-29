/**
 * Central UI Rules - Token-Based System
 * Single source of truth for all UI styling decisions
 *
 * Minimal, reusable tokens based on ACTUAL usage patterns.
 * When in doubt, write plain Tailwind instead of adding new tokens.
 */

export const UI_RULES = {
  // Header
  header: {
    base: "bg-white border-b border-gray-300 w-full h-20 flex items-center",
    height: "h-20",
    paddingExpanded: "py-16",
    paddingCollapsed: "py-12",
  },

  // Layout Structure
  layout: {
    // Page wrapper (gray background)
    pageWrapper: "flex w-full flex-1 bg-[#f0f0f0]",

    // Content padding
    pageContent: "p-8",
    pageContentMobile: "p-4",

    // Section card (white with border)
    section: " bg-white rounded-lg p-6 border border-gray-300",

    // Section header (gray background)
    sectionHeader:
      "text-lg font-semibold text-gray-800 bg-gray-50 -m-6 mb-4 p-6 pb-2 border-b border-gray-200 rounded-t-lg",

    // Right sidebar panel
    rightPanel: "w-[576px] flex-shrink-0",

    // Dividers
    divider: "border-t border-gray-200",
    dividerHorizontal: "border-l border-gray-300",
  },

  // Form Elements
  form: {
    fieldContainer: "space-y-4",
    field: "flex justify-between items-center gap-2",
    input:
      "w-full px-4 py-2 border border-gray-300 rounded-md focus:outline-none focus:ring-2 focus:ring-blue-500 focus:border-transparent",
    select:
      "w-full border border-gray-300 rounded px-3 py-2 text-gray-700 focus:outline-none focus:border-primary",
    checkbox: "w-6 h-6 accent-primary",
    label: "text-sm font-medium text-gray-700",
    error: "text-red-600 text-sm mt-1",
  },

  // Buttons
  button: {
    base: "font-medium rounded transition-colors duration-200",
    primary:
      "bg-primary text-white hover:bg-primary-hover rounded-lg active:bg-primary-active py-3 px-4",
    secondary: "bg-gray-100 text-gray-700 hover:bg-gray-200 active:bg-gray-300",
    ghost: "bg-transparent text-gray-900 hover:bg-gray-100 active:bg-gray-200",
    danger: "bg-red-600 text-white hover:bg-red-700 active:bg-red-800",
    disabled: "bg-gray-300 text-gray-500 cursor-not-allowed",
    sizes: {
      sm: "px-3 py-1.5 text-sm",
      md: "px-4 py-2 text-base",
      lg: "px-6 py-3 text-lg",
    },
  },

  // Icon/Control Buttons
  controlButton:
    "p-2 hover:bg-gray-100 active:bg-gray-200 rounded transition-colors touch-manipulation text-gray-700",

  // Card styles (alternative to section)
  card: {
    base: "bg-white rounded-lg border border-gray-300 p-6",
  },

  // Typography
  text: {
    heading3: "text-xl font-semibold text-gray-900",
    sectionTitle: "text-lg font-semibold text-gray-800",
    label: "text-sm font-medium text-gray-700",
    body: "text-base text-gray-700",
    small: "text-sm text-gray-700",
    muted: "text-gray-600",
    mutedSmall: "text-xs text-gray-500",
    textPrimary: "text-gray-900",
    textSecondary: "text-gray-600",
  },

  // Status & Colors
  status: {
    success: "text-green-600",
    warning: "text-orange-600",
    error: "text-red-600",
    info: "text-blue-600",
  },

  colors: {
    textPrimary: "text-gray-900",
    textSecondary: "text-gray-600",
    statusSuccess: "text-green-600",
    statusSuccessBg: "bg-green-50",
    statusWarning: "text-orange-600",
    statusWarningBg: "bg-orange-50",
    statusError: "text-red-600",
    statusErrorBg: "bg-red-50",
    statusInfo: "text-blue-600",
    statusInfoBg: "bg-blue-50",
    borderLight: "border-gray-200",
    borderDefault: "border-gray-300",
    bgGray: "bg-gray-50",
    bgGrayLight: "bg-gray-100",
  },

  // Spacing utilities (minimal set of commonly used spacing)
  spacing: {
    p2: "p-2",
    p3: "p-3",
    p4: "p-4",
    p6: "p-6",
    gap2: "gap-2",
    gap3: "gap-3",
    gap4: "gap-4",
  },
};

/**
 * Utility function to combine CSS classes
 * Filters out falsy values
 */
export const cn = (...classes: (string | undefined | false)[]): string => {
  return classes.filter(Boolean).join(" ");
};
