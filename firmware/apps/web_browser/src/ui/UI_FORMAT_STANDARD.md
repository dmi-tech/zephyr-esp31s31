# UNIFIED UI FORMAT STANDARD

Đây là file ghi nhớ cấu trúc UI chung cho toàn bộ project. Đọc file này để hiểu và refactor UI của bất kỳ page nào.

---

## ⚠️ IMPORTANT: REFACTORING TYPES

Khi request refactor, **phân biệt rõ ràng** các loại:

### 1️⃣ COLOR LAYER REFACTORING (Chỉ sửa màu)

- **Request**: "Refactor color layer của page X"
- **Scope**: Chỉ thay đổi `bg-white` / `bg-[#f0f0f0]` theo rule Level 0→1→2→3
- **Không thay đổi**: Layout structure, columns, components
- **Ví dụ**: `bg-gray-100` → `bg-[#f0f0f0]`, `bg-neutral-50` → `bg-white`

### 2️⃣ STRUCTURE LAYOUT REFACTORING (Sửa cấu trúc)

- **Request**: "Refactor structure của page X"
- **Scope**: Thay đổi cấu trúc layout, header, responsive
- **Không ghi đè**: Existing color từ file (nếu không được specify)
- **Ví dụ**: Thêm columns, ẩn sections, change widths

### 3️⃣ HEADER ONLY REFACTORING (Chỉ sửa header)

- **Request**: "Refactor header của page X" hoặc "Chỉ refactor phần header"
- **Scope**: Chỉ thay đổi header section (title, subtitle, actions, styling)
- **Không thay đổi**: Toàn bộ content area
- **Ví dụ**: Thêm `border-b`, `bg-white`, padding chuẩn, styling theo standard

### 4️⃣ FULL REFACTORING (Cả color + structure)

- **Request**: "Full refactor page X theo standard"
- **Scope**: Sửa cả color layer VÀ structure layout
- **Result**: Page tuân theo standard hoàn toàn

---

## 📋 LAYOUT STRUCTURE

```
┌─────────────────────────────────────────────────────────────────┐
│ HEADER (bg-white) - Title + Action buttons                      │
├────────────┬─────────────────────────────┬─────────────────────┤
│  LEFT      │      MAIN                   │      RIGHT          │
│  25%       │      50%                    │      25%            │
│ (Tools)    │ (Content)                   │ (Settings)          │
│            │                             │                     │
│ bg-white   │      bg-white               │      bg-white       │
│            │                             │                     │
│ - Filters  │ - List/Table                │ - Config panel      │
│ - Widgets  │ - Forms                     │ - Detail panel      │
│ - Stats    │ - Results                   │ - Quick actions     │
│            │ - Messages                  │ - Toggle: hide/show │
│            │ - Empty states              │                     │
└────────────┴─────────────────────────────┴─────────────────────┘
```

**Root background**: `bg-[#f0f0f0]`

---

## 🎨 COLOR LAYER RULE (IMPORTANT - LỚP MÀU XOAY CHIỀU)

**Quy tắc áp dụng khi làm COLOR LAYER REFACTORING**

Không dùng random màu theo component type. Phải tuân theo độ sâu (nesting level):

```
Level 0 (Root):     bg-[#f0f0f0]  ← Root content area
    ↓
Level 1:            bg-white      ← Header, Columns, Major containers
    ↓
Level 2:            bg-[#f0f0f0]  ← Nested boxes inside columns
    ↓
Level 3:            bg-white      ← Deeply nested components
```

**Chuyển đổi mapping**:

- `bg-gray-100`, `bg-slate-100`, `bg-neutral-100` → `bg-[#f0f0f0]` ✓
- `bg-white`, `bg-slate-50` → `bg-white` ✓
- Random màu → Apply rule Level 0→1→2→3 ✓

**Ví dụ**:

- Root page: `bg-[#f0f0f0]` ✓
- Header container: `bg-white` ✓
- Tools box inside LeftColumn: `bg-[#f0f0f0]` ✓
- Item card inside Tools box: `bg-white` ✓

---

## 📦 COMPONENTS

### 1. PageHeader

**Where**: Top of page, fixed [stretches full width]
**Background**: `bg-white`
**Height**: ~60–80px (py-3 sm:py-4 md:py-5)

```
┌──────────────────────────────────────┐
│ [Title]              [Action buttons] │
│ [Optional subtitle]                  │
└──────────────────────────────────────┘
```

**Props**:

- `title: string` - Page title
- `subtitle?: string` - Optional subtitle
- `actions?: React.ReactNode` - Right-side buttons

**Tailwind**:

```
border-b border-neutral-200 bg-white
px-3 sm:px-4 md:px-6 py-3 sm:py-4 md:py-5
flex flex-col sm:flex-row items-center sm:justify-between gap-3 sm:gap-4
```

**Mobile behavior**: Title + Actions căn giữa (stacked)
**Desktop behavior**: Title trái, Actions phải (justify-between)

---

### 2. LeftColumn (25%)

**Purpose**: Tools, filters, widgets, stats
**Mobile**: Hidden (order changes, becomes full-width on mobile)
**Background**: Level 1 = `bg-white`

**Structure**:

```
┌─ Header section ────────────────────┐
│ Title                               │
│ Subtitle                            │
├─────────────────────────────────────┤
│ Content (p-2 sm:p-3)                │
│ - Filter list                       │
│ - Widget buttons                    │
│ - Quick stats (NestedBox)           │
│                                     │
└─────────────────────────────────────┘
```

**Tailwind**:

```
col-span-12 lg:col-span-3
rounded-lg border border-neutral-200 bg-white
```

---

### 3. MainColumn (50% / expands to 75% when right hidden)

**Purpose**: Main content area, changes based on left column selection
**Background**: Level 1 = `bg-white`

**Structure**:

```
┌─ Header section ────────────────────┐
│ Title                               │
│ Subtitle                            │
├─────────────────────────────────────┤
│ Content (space-y-3 sm:space-y-4)    │
│ - Render based on activeWidgetId    │
│ - Table, List, Form, Messages       │
│                                     │
│ flex-1 overflow-y-auto              │
└─────────────────────────────────────┘
```

**Tailwind**:

```
col-span-12 lg:col-span-6
rounded-lg border border-neutral-200 bg-white
space-y-3 sm:space-y-4 p-3 sm:p-4
```

---

### 4. RightColumn (25%, Optional & Toggleable)

**Purpose**: Settings, config, detail panel
**Background**: Level 1 = `bg-white`
**Control**: `showRightColumn: boolean` prop

**Structure**:

```
┌─ Header section ────────────────────┐
│ Title                               │
│ Subtitle                            │
├─────────────────────────────────────┤
│ Content (p-2 sm:p-3)                │
│ - Device settings                   │
│ - Edit form                         │
│ - Config options                    │
│                                     │
└─────────────────────────────────────┘
```

**Tailwind**:

```
col-span-12 lg:col-span-3
rounded-lg border border-neutral-200 bg-white
```

---

### 5. NestedBox (for Level 2 backgrounds)

**Purpose**: Create nested containers inside columns that need `bg-[#f0f0f0]`
**Background**: Level 2 = `bg-[#f0f0f0]`

**Tailwind**:

```
rounded-md border border-neutral-200 bg-[#f0f0f0] p-2 sm:p-3
```

---

## 📐 RESPONSIVE BEHAVIOR

### Desktop (lg+)

```
┌────────┬──────────────┬────────┐
│ Left   │ Main         │ Right  │
│ 25%    │ 50%          │ 25%    │
└────────┴──────────────┴────────┘
```

### Tablet & Mobile (< lg)

```
┌────────────────────────────┐
│ Left (full width, order-1) │
├────────────────────────────┤
│ Main (full width, order-2) │
├────────────────────────────┤
│ Right (full width, order-3)│
└────────────────────────────┘
```

---

## 🔧 REFACTORING CHECKLISTS

### Checklist: HEADER ONLY REFACTORING

When request: "Refactor header của page X" hoặc "Chỉ refactor phần header"

- [ ] Header background: `bg-white` ✓
- [ ] Header border: `border-b border-neutral-200` ✓
- [ ] Header padding: `px-3 sm:px-4 md:px-6 py-3 sm:py-4 md:py-5` ✓
- [ ] Header layout: `flex flex-col sm:flex-row items-center sm:justify-between gap-3 sm:gap-4` ✓
- [ ] Mobile behavior: Title + Actions căn **giữa** (center) ✓
- [ ] Desktop behavior: Title trái, Actions phải (justify-between) ✓
- [ ] Title styling: Clear, bold text (h1)
- [ ] Subtitle (if any): Gray color, smaller font
- [ ] Action buttons (if any): Right-aligned on desktop, center on mobile
- [ ] ✅ Done: Header only changed, content area untouched

### Checklist: COLOR LAYER REFACTORING

When request: "Refactor color layer của page X"

- [ ] Review all `bg-*` classes
- [ ] Root page: `bg-[#f0f0f0]` ✓
- [ ] Level 1 (Header, Columns): `bg-white` ✓
- [ ] Level 2 (Nested inside columns): `bg-[#f0f0f0]` ✓
- [ ] Level 3 (Deeply nested): `bg-white` ✓
- [ ] Replace random bg colors using the mapping above
- [ ] ✅ Done: Only color changed, structure untouched

### Checklist: STRUCTURE LAYOUT REFACTORING

When request: "Refactor structure của page X"

- [ ] Determine what layout is needed
- [ ] Keep/Remove columns as needed
- [ ] Check responsive behavior
- [ ] Update grid spans (col-span)
- [ ] Update order if needed (on mobile)
- [ ] ✅ Done: Structure changed, color preserved

### Checklist: FULL REFACTORING (Color + Structure)

When request: "Full refactor page X theo standard"

- [ ] ✅ Header Checklist
- [ ] ✅ Structure Checklist
- [ ] ✅ Color Layer Checklist
- [ ] Responsive: Mobile stacked, Desktop grid
- [ ] ✅ Done: Full standard applied

---

## 🎯 DESIGN GOALS

✅ **Consistency**: All pages follow same structure
✅ **Modularity**: Can choose different layouts based on page needs
✅ **Predictability**: Users know where to find tools, content, settings
✅ **Responsive**: Works on mobile (stacked), tablet, desktop (grid)
✅ **Maintainability**: Easy to refactor using strict rules
✅ **Clarity**: Color layer prevents visual confusion
✅ **Accessibility**: Clear hierarchy, semantic HTML

---

## 🚀 HOW TO REQUEST REFACTORING

### Example Requests:

1. **Header only**:
   - "Refactor header của [page name]"
   - "Chỉ refactor phần header"
   - "Header refactoring for [page name]"

2. **Color only**:
   - "Refactor color layer of [page name]"
   - "Apply color layer rule to [page name]"

3. **Structure only**:
   - "Refactor structure của page X"
   - "Change [page name] layout"

4. **Full refactoring**:
   - "Full refactor [page name] theo standard"

5. **Specific change**:
   - "Change MainColumn color from gray to white"
   - "Add LeftColumn filters to [page name]"

### I will:

✅ Read this file to understand the request
✅ Identify EXACT scope (color / structure / header / specific change)
✅ Apply ONLY what was requested, don't over-refactor
✅ Keep unrequested parts untouched
✅ Ensure responsive behavior is maintained

---

**File last updated**: April 2, 2026
**Standard Version**: 2.0
**Applies to**: Entire project (all features, all sections)
