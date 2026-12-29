import { Link, Route, Switch, useLocation, Redirect } from "wouter";
import type { ComponentType } from "preact";
import { Fragment, h } from "preact";
import { useState, useEffect } from "preact/hooks";
import { ConnectedDevice } from "./views/connected-device";
import { About } from "./views/about";
import SplashScreen from "./components/SplashScreen";
import { Dashboard } from "./views/dashboard";
import LogsAndReports from "./views/logs-and-reports";
import GatewayConfig from "./views/gateway-config";
import ConfigureWifi from "./views/configure-wifi";
import FirmwareUpdate from "./views/firmware-update";
import GuideModal from "./components/GuideModal";
import {
  ArrowLeftIcon,
  MenuIcon,
  HelpIcon,
} from "./components/icons";
import {
  Home,
  Cpu,
  FileText,
  Wifi,
  Download,
  Info,
  Router,
} from "lucide-preact";
import { useIsMobile } from "./utils/useMediaQuery";
import { DeviceConfiguration } from "./views/device-configuration";
import { LOGO } from "./constants/logo.base64";

// Types
type IconComponent = ComponentType<Record<string, unknown>>;

interface NavItem {
  path: string;
  label: string;
  icon: IconComponent;
  component: ComponentType<any>;
}

// Navigation Configuration
const navItems: NavItem[] = [
  {
    path: "/index.html",
    label: "Dashboard",
    icon: Home,
    component: Dashboard,
  },
  {
    path: "/gatewayc-config",
    label: "Gateway Config",
    icon: Router,
    component: GatewayConfig,
  },
  {
    path: "/device-configuration",
    label: "Device Configuration",
    icon: Cpu,
    component: DeviceConfiguration,
  },
  {
    path: "/logs-and-reports",
    label: "Logs & Reports",
    icon: FileText,
    component: LogsAndReports,
  },
  {
    path: "/connected-device",
    label: "Connected Device",
    icon: Wifi,
    component: ConnectedDevice,
  },
  {
    path: "/update-firmware",
    label: "Firmware Update",
    icon: Download,
    component: FirmwareUpdate,
  },
  { path: "/about", label: "About", icon: Info, component: About },
];

// Components
const NavLink = ({
  path,
  label,
  icon: Icon,
  isExpanded,
  currentLocation,
  onNavigate,
}: {
  path: string;
  label: string;
  icon: IconComponent;
  isExpanded: boolean;
  currentLocation: string;
  onNavigate?: () => void;
}) => (
  <Link href={path} onClick={onNavigate}>
    <div
      class={`p-4 cursor-pointer flex items-center ${
        isExpanded ? "gap-3" : "gap-0 justify-center"
      } active:bg-white/20 ${
        currentLocation === path ? "bg-primary-hover" : "hover:bg-white/10"
      }`}
    >
      <div class="min-w-[28px] flex justify-center">
        {h(Icon, {
          size: isExpanded ? 25 : 30,
          strokeWidth: 1.7,
          class: currentLocation === path ? "text-primary-text-active" : "",
        } as any)}
      </div>
      <span
        class={`text-lg transition-all duration-300 ${
          isExpanded ? "opacity-100 flex-1" : "opacity-0 w-0"
        } overflow-hidden whitespace-nowrap ${
          currentLocation === path ? "text-primary-text-active" : ""
        }`}
      >
        {label}
      </span>
    </div>
  </Link>
);

const useSplashScreen = () => {
  const [showSplash, setShowSplash] = useState(true);

  useEffect(() => {
    const handleBeforeUnload = () => setShowSplash(true);
    window.addEventListener("beforeunload", handleBeforeUnload);
    return () => window.removeEventListener("beforeunload", handleBeforeUnload);
  }, []);

  return { showSplash, setShowSplash };
};

export const App = () => {
  const [location] = useLocation();
  const [isExpanded, setIsExpanded] = useState(false);
  const [isMobileMenuOpen, setIsMobileMenuOpen] = useState(false);
  const isMobile = useIsMobile();
  const [showGuide, setShowGuide] = useState(false);
  const [currentGuideStep, setCurrentGuideStep] = useState(1);
  const { showSplash, setShowSplash } = useSplashScreen();

  // Auto-close mobile menu when route changes
  useEffect(() => {
    if (isMobile) {
      setIsMobileMenuOpen(false);
    }
  }, [location, isMobile]);

  useEffect(() => {
    setShowGuide(false);
    setCurrentGuideStep(1);
  }, [location]);

  // Auto-collapse sidebar on mobile
  useEffect(() => {
    if (isMobile) {
      setIsExpanded(false);
    }
  }, [isMobile]);

  const openGuide = () => {
    setCurrentGuideStep(1);
    setShowGuide(true);
  };

  const closeGuide = () => {
    setShowGuide(false);
    setCurrentGuideStep(1);
  };

  // Ensure help modal is mobile-only
  useEffect(() => {
    if (!isMobile) closeGuide();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [isMobile]);

  const handleGuideNext = () => {
    const TOTAL_STEPS = 6;
    setCurrentGuideStep((prev) => {
      if (prev < TOTAL_STEPS) return prev + 1;
      // Last step -> close guide
      setShowGuide(false);
      return 1;
    });
  };

  if (showSplash) {
    return <SplashScreen onFinish={() => setShowSplash(false)} />;
  }

  if (location === "/configure-wifi") {
    return <ConfigureWifi />;
  }

  if (location === "/" || location === "/login") {
    return <Redirect to="/index.html" />;
  }

  return (
    <div class="flex h-screen relative">
      {/* Mobile Menu Overlay */}
      <div
        class={`fixed inset-0 bg-black/50 z-40 md:hidden transition-opacity duration-300 ${
          isMobileMenuOpen
            ? "opacity-100 pointer-events-auto"
            : "opacity-0 pointer-events-none"
        }`}
        onClick={() => setIsMobileMenuOpen(false)}
      />

      {/* Sidebar */}
      <div
        class={`fixed left-0 top-0 h-full flex flex-col bg-primary text-white transition-all duration-300 ease-in-out z-50 ${
          isMobile
            ? isMobileMenuOpen
              ? "w-64 translate-x-0"
              : "-translate-x-full w-64 pointer-events-none"
            : isExpanded
              ? "w-64"
              : "w-28"
        }`}
      >
        {/* Logo */}
        <div class="md:hidden h-24 flex items-center justify-center bg-primary border-b border-white/20 shrink-0">
          <img src={LOGO} alt="Site logo" class="h-16 w-auto" />
        </div>
        <div class="hidden md:flex items-center justify-center bg-primary border-b border-white/20 py-4">
          <img
            src={LOGO}
            alt="Site logo"
            class={`transition-all ${isExpanded ? "w-28 h-24" : "w-20 h-16"}`}
          />
        </div>

        <div class={`border-b border-white/20 px-3 py-3 text-xs leading-5 text-white/85 ${
          isExpanded ? "text-left" : "text-center"
        }`} role="status">
          <strong class="block text-white">Diagnostic view</strong>
          <span class={isExpanded ? "" : "sr-only"}>
            This board does not accept configuration changes here. Use protected setup or OTAFleet Console.
          </span>
        </div>

        <div class="flex-1 overflow-y-auto">
          {navItems.map((item) => (
            <Fragment key={item.path}>
              <NavLink
                {...item}
                isExpanded={isMobile ? true : isExpanded}
                currentLocation={location}
                onNavigate={() => isMobile && setIsMobileMenuOpen(false)}
              />
            </Fragment>
          ))}
        </div>

        {!isMobile && (
          <button
            onClick={() => setIsExpanded(!isExpanded)}
            class={`p-4 w-full cursor-pointer flex items-center hover:bg-white/10 transition-colors duration-200 border-t border-white/20 ${
              isExpanded ? "gap-3" : "gap-0 justify-center"
            }`}
          >
            <div
              class={`min-w-[28px] flex justify-center transition-transform duration-300 ${
                isExpanded ? "" : "rotate-180"
              }`}
            >
              <ArrowLeftIcon size={isExpanded ? 22 : 26} />
            </div>
            <span
              class={`text-lg transition-all duration-300 ${
                isExpanded ? "opacity-100 flex-1" : "opacity-0 w-0"
              } overflow-hidden whitespace-nowrap`}
            >
              {isExpanded ? "Collapse" : ""}
            </span>
          </button>
        )}
      </div>

      {/* Mobile Menu Button */}
      <button
        onClick={() => setIsMobileMenuOpen((v) => !v)}
        class="md:hidden fixed top-12 left-4 -translate-y-1/2 z-30 p-3 bg-primary text-white rounded-lg hover:bg-primary-dark transition-colors"
        aria-label="Menu"
      >
        <MenuIcon />
      </button>

      {/* Mobile Help Button */}
      <button
        onClick={openGuide}
        class="md:hidden fixed bottom-4 right-4 z-50 p-4 bg-primary hover:bg-primary-dark text-white rounded-full transition-colors touch-manipulation"
        aria-label="Help"
      >
        <HelpIcon />
      </button>

      <div
        class={`flex-1 md:h-screen flex md:items-center md:justify-center transition-all duration-300 ease-in-out ${
          isMobile ? "ml-0" : isExpanded ? "ml-64" : "ml-28"
        }`}
      >
        <Switch>
          <Route path="/login" component={() => <Redirect to="/index.html" />} />
          {navItems.map((item) => {
            const Component = item.component as any;
            return (
              <Fragment key={item.path}>
                <Route
                  path={item.path}
                  component={() => <Component sidebarExpanded={isExpanded} />}
                />
              </Fragment>
            );
          })}
        </Switch>
      </div>

      {showGuide && (
        <GuideModal
          currentStep={currentGuideStep}
          onClose={closeGuide}
          onNext={handleGuideNext}
        />
      )}
    </div>
  );
};
