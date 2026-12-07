import { useState, useEffect, type FC } from 'react';
import { SettingGroup, Button, CodeBadge } from '../components/UIKit';
import { useTranslation } from 'react-i18next';
import {
  ExternalLink,
  Layers,
  User,
  ShieldCheck,
  GitBranch,
  MemoryStick,
  ChevronDown,
  ScrollText,
  Compass,
  Sparkles,
  Users,
  SlidersHorizontal,
  BookOpen,
} from 'lucide-react';
import type { NavId } from '../config/routes';
import { bridgeRequest, openExternalUrl } from '../hooks/useBridge';
import './AboutPage.css';

export interface AboutPageProps {
  onNavigate?: (nav: NavId) => void;
  onOpenChangelog?: () => void;
}

type DepPurposeKey =
  | 'about.depPurpose.cppStandard'
  | 'about.depPurpose.rustSimd'
  | 'about.depPurpose.rustClipboard'
  | 'about.depPurpose.rustCliMcp'
  | 'about.depPurpose.rustPicasaViewer'
  | 'about.depPurpose.rustWindowKitSlint'
  | 'about.depPurpose.direct2d'
  | 'about.depPurpose.llHooks'
  | 'about.depPurpose.ddcBrightness'
  | 'about.depPurpose.ntfsEngine'
  | 'about.depPurpose.pinyin'
  | 'about.depPurpose.ppocrDirectml'
  | 'about.depPurpose.winhttpTranslate'
  | 'about.depPurpose.opencv'
  | 'about.depPurpose.ffmpeg'
  | 'about.depPurpose.windowsOcr'
  | 'about.depPurpose.ifilterShellProps'
  | 'about.depPurpose.uiaShell'
  | 'about.depPurpose.webview2'
  | 'about.depPurpose.react'
  | 'about.depPurpose.vite'
  | 'about.depPurpose.i18next'
  | 'about.depPurpose.lucideIcons'
  | 'about.depPurpose.designTokens'
  | 'about.depPurpose.sqliteZlib'
  | 'about.depPurpose.luaSol2'
  | 'about.depPurpose.spdlog'
  | 'about.depPurpose.nlohmannJson'
  | 'about.depPurpose.gtest'
  | 'about.depPurpose.innoSetup';

interface DependencyInfo {
  name: string;
  version: string;
  purpose: DepPurposeKey;
}

const TECH_STACK: DependencyInfo[] = [
  // 第一梯队：核心底座与硬核原生性能 (Native Core & Hardware Acceleration)
  { name: 'C++20',                          version: 'MSVC v145 · x64 / ARM64',        purpose: 'about.depPurpose.cppStandard' },
  { name: 'Rust (SIMD Content Kernel)',     version: 'Edition 2021 · AVX2 / NEON',     purpose: 'about.depPurpose.rustSimd' },
  { name: 'Rust Clipboard Kernel',          version: 'Edition 2021 · Zero-Deps',       purpose: 'about.depPurpose.rustClipboard' },
  { name: 'Rust CLI & MCP Server',          version: 'Edition 2021 · Zero-Deps · MCP', purpose: 'about.depPurpose.rustCliMcp' },
  { name: 'Rust Picasa Viewer',             version: 'D3D11 · DComp · resvg 0.45',     purpose: 'about.depPurpose.rustPicasaViewer' },
  { name: 'Rust WindowKit & Slint Fluent',  version: 'Edition 2021 · Slint 1.19.1',    purpose: 'about.depPurpose.rustWindowKitSlint' },
  { name: 'Direct2D & DirectComposition',   version: 'GPU Hardware',                   purpose: 'about.depPurpose.direct2d' },
  { name: 'Win32 LL Hooks & Raw Input',     version: 'Native API',                     purpose: 'about.depPurpose.llHooks' },
  { name: 'DDC/CI & WMI Display',           version: 'dxva2 · root\\wmi',              purpose: 'about.depPurpose.ddcBrightness' },

  // 第二梯队：垂直业务引擎与多媒体管线 (Domain Engines & Multimedia)
  { name: 'NTFS MFT & USN Journal',         version: 'Kernel I/O',                     purpose: 'about.depPurpose.ntfsEngine' },
  { name: 'PinyinEngine',                   version: 'Built-in',                       purpose: 'about.depPurpose.pinyin' },
  { name: 'PP-OCRv6 & MI-GAN 512',          version: 'DirectML GPU · 100% Offline',    purpose: 'about.depPurpose.ppocrDirectml' },
  { name: 'WinHTTP & DPAPI Translate',      version: 'Free AI · Dual-Source · BYOK',   purpose: 'about.depPurpose.winhttpTranslate' },
  { name: 'OpenCV & quirc',                 version: '4.12',                           purpose: 'about.depPurpose.opencv' },
  { name: 'FFmpeg & WASAPI',                version: '8.1',                            purpose: 'about.depPurpose.ffmpeg' },
  { name: 'Windows.Media.Ocr & Pdf',        version: '100% Offline',                   purpose: 'about.depPurpose.windowsOcr' },
  { name: 'Windows IFilter & Shell Props',  version: 'COM · Property System',          purpose: 'about.depPurpose.ifilterShellProps' },
  { name: 'UIAutomation & Shell COM',       version: 'System API',                     purpose: 'about.depPurpose.uiaShell' },

  // 第三梯队：现代化人机交互与展现容器 (Modern UI, Shell & Design Tokens)
  { name: 'WebView2',                       version: '1.0.4022 · Evergreen',           purpose: 'about.depPurpose.webview2' },
  { name: 'React & TypeScript',             version: '19.2 / 6.0',                     purpose: 'about.depPurpose.react' },
  { name: 'Vite',                           version: '8.3',                            purpose: 'about.depPurpose.vite' },
  { name: 'i18next & react-i18next',        version: '26.7 / 17.0 · 8 Locales',        purpose: 'about.depPurpose.i18next' },
  { name: 'Lucide Icons',                   version: '1.21',                           purpose: 'about.depPurpose.lucideIcons' },
  { name: 'CSS Design Tokens',              version: 'Native CSS',                     purpose: 'about.depPurpose.designTokens' },

  // 第四梯队：数据存储、扩展性与工程门禁 (Storage, Scripting & QA Gates)
  { name: 'WinSQLite3 & zlib',              version: 'System API / 1.3',               purpose: 'about.depPurpose.sqliteZlib' },
  { name: 'Lua + sol2',                     version: '5.5 / 3.5',                      purpose: 'about.depPurpose.luaSol2' },
  { name: 'spdlog',                         version: '1.17',                           purpose: 'about.depPurpose.spdlog' },
  { name: 'nlohmann/json',                  version: '3.12',                           purpose: 'about.depPurpose.nlohmannJson' },
  { name: 'GoogleTest & Vitest',            version: '1.17 / 4.1',                     purpose: 'about.depPurpose.gtest' },
  { name: 'Inno Setup',                     version: '6.7',                            purpose: 'about.depPurpose.innoSetup' },
];

export const AboutPage: FC<AboutPageProps> = ({ onNavigate, onOpenChangelog }) => {
  const { t } = useTranslation();
  const [version, setVersion] = useState(__TOOLS3000_VERSION__);
  const [buildDate, setBuildDate] = useState(__TOOLS3000_BUILD_DATE__);

  useEffect(() => {
    void bridgeRequest<{ version?: unknown; buildDate?: unknown }>('app.getSystemInfo')
      .then((info) => {
        if (typeof info.version === 'string' && info.version.trim()) setVersion(info.version);
        if (typeof info.buildDate === 'string' && info.buildDate.trim()) setBuildDate(info.buildDate.trim());
      })
      .catch(() => undefined);
  }, []);

  return (
    <div className="about-page" style={{ animation: 'fadeIn 0.3s ease' }}>
      {/* ── 单体旗舰品牌名片卡 (精简去重 · 聚焦核心操作与元信息) ── */}
      <section className="about-showcase-card" aria-label={t('about.title')}>
        <div className="about-showcase-card__top">
          <div className="about-showcase-card__brand">
            <div className="about-showcase-card__logo-frame">
              <img
                src="/logo.svg"
                width={44}
                height={44}
                className="about-showcase-card__logo"
                alt="Tools3000"
                draggable={false}
                decoding="async"
              />
            </div>
            <div className="about-showcase-card__identity">
              <div className="about-showcase-card__title-row">
                <h2 className="about-showcase-card__title">Tools3000</h2>
                <CodeBadge>{buildDate ? `v${version} · ${buildDate}` : `v${version}`}</CodeBadge>
              </div>
              <p className="about-showcase-card__subtitle">{t('about.subtitle')}</p>
            </div>
          </div>

          <div className="about-hero__actions">
            <Button
              variant="secondary"
              size="sm"
              onClick={() => {
                if (onOpenChangelog) {
                  onOpenChangelog();
                } else {
                  window.dispatchEvent(new CustomEvent('tools3000:open-changelog'));
                }
              }}
            >
              <ScrollText size={13} />
              <span>{t('about.viewChangelogBtn')}</span>
            </Button>

            {onNavigate && (
              <Button variant="secondary" size="sm" onClick={() => onNavigate('performance')}>
                <MemoryStick size={13} />
                <span>{t('about.openPerformancePageBtn')}</span>
              </Button>
            )}
          </div>
        </div>

        <p className="about-desc">{t('about.description')}</p>

        <div className="about-meta-row">
          <div className="about-meta-item">
            <User size={13} className="about-meta-icon" />
            <span className="about-meta-label">{t('about.author')}:</span>
            <a
              href="https://github.com/yuan278501381"
              target="_blank"
              rel="noopener noreferrer"
              className="about-meta-link"
              onClick={(e) => {
                e.preventDefault();
                void openExternalUrl('https://github.com/yuan278501381');
              }}
              title={t('about.authorGithubTip', 'Visit original author GitHub profile')}
            >
              <strong className="about-meta-val">Yy1</strong>
              <span className="about-meta-handle">(@yuan278501381)</span>
              <ExternalLink size={11} className="about-meta-ext" />
            </a>
          </div>
          <div className="about-meta-item">
            <GitBranch size={13} className="about-meta-icon" />
            <span className="about-meta-label">{t('about.repository')}:</span>
            <a
              href="https://github.com/yuan278501381/Tools3000"
              target="_blank"
              rel="noopener noreferrer"
              className="about-meta-link"
              onClick={(e) => {
                e.preventDefault();
                void openExternalUrl('https://github.com/yuan278501381/Tools3000');
              }}
              title={t('about.repositoryTip', 'Visit GitHub open source repository')}
            >
              <strong className="about-meta-val">yuan278501381/Tools3000</strong>
              <ExternalLink size={11} className="about-meta-ext" />
            </a>
          </div>
          <div className="about-meta-item">
            <ShieldCheck size={13} className="about-meta-icon" />
            <span className="about-meta-label">{t('about.license')}:</span>
            <a
              href="https://github.com/yuan278501381/Tools3000/blob/main/LICENSE"
              target="_blank"
              rel="noopener noreferrer"
              className="about-meta-link"
              onClick={(e) => {
                e.preventDefault();
                void openExternalUrl('https://github.com/yuan278501381/Tools3000/blob/main/LICENSE');
              }}
              title={t('about.licenseTip', 'View GNU GPL v3.0 license details')}
            >
              <strong className="about-meta-val">GPL-3.0 License</strong>
              <ExternalLink size={11} className="about-meta-ext" />
            </a>
          </div>
        </div>
      </section>

      {/* ── 产品缘起与社区共创理念（三张横向理念卡 + 可折叠作者自述） ── */}
      <SettingGroup title={t('about.storySectionTitle')} icon={<Compass size={20} strokeWidth={2.5} />}>
        <div className="about-story-card">
          <div className="about-pillars">
            <article className="about-pillar-item">
              <div className="about-pillar-item__head">
                <span className="about-pillar-item__icon" aria-hidden="true">
                  <Sparkles size={15} strokeWidth={2.2} />
                </span>
                <h3 className="about-pillar-item__title">{t('about.pillarOriginTitle')}</h3>
              </div>
              <p className="about-pillar-item__desc">{t('about.pillarOriginDesc')}</p>
            </article>

            <article className="about-pillar-item">
              <div className="about-pillar-item__head">
                <span className="about-pillar-item__icon" aria-hidden="true">
                  <Users size={15} strokeWidth={2.2} />
                </span>
                <h3 className="about-pillar-item__title">{t('about.pillarCommunityTitle')}</h3>
              </div>
              <p className="about-pillar-item__desc">{t('about.pillarCommunityDesc')}</p>
            </article>

            <article className="about-pillar-item">
              <div className="about-pillar-item__head">
                <span className="about-pillar-item__icon" aria-hidden="true">
                  <SlidersHorizontal size={15} strokeWidth={2.2} />
                </span>
                <h3 className="about-pillar-item__title">{t('about.pillarRestraintTitle')}</h3>
              </div>
              <p className="about-pillar-item__desc">{t('about.pillarRestraintDesc')}</p>
            </article>
          </div>

          <details className="about-story-details">
            <summary className="about-story-details__summary">
              <span className="about-story-details__summary-left">
                <BookOpen size={15} strokeWidth={2.1} className="about-story-details__icon" aria-hidden="true" />
                <span className="about-story-details__summary-text">{t('about.storyDrawerSummary')}</span>
              </span>
              <ChevronDown size={16} strokeWidth={2} className="about-tech-details__chevron" aria-hidden="true" />
            </summary>
            <div className="about-story-details__body">
              <p>{t('about.storyParaOrigin')}</p>
              <p>{t('about.storyParaCommunity')}</p>
              <p>{t('about.storyParaAudience')}</p>
              <p className="about-story-details__callout">{t('about.storyParaNameAndInvite')}</p>
            </div>
          </details>
        </div>
      </SettingGroup>

      {/* ── 可折叠技术栈与开源组件矩阵（默认收起，保持首屏清爽） ── */}
      <SettingGroup title={t('about.techStack')} icon={<Layers size={20} strokeWidth={2.5} />}>
        <details className="about-tech-details">
          <summary className="about-tech-details__summary">
            <span className="about-tech-details__summary-text">
              {t('about.techStackSummary', { count: TECH_STACK.length })}
            </span>
            <ChevronDown size={16} strokeWidth={2} className="about-tech-details__chevron" aria-hidden="true" />
          </summary>
          <div className="about-tech-details__body">
            <div className="about-deps">
              {TECH_STACK.map((dep) => (
                <div key={dep.name} className="about-dep-item">
                  <div className="about-dep-item__top">
                    <span className="about-dep-name">{dep.name}</span>
                    <CodeBadge variant="muted">{dep.version}</CodeBadge>
                  </div>
                  <span className="about-dep-purpose">{t(dep.purpose)}</span>
                </div>
              ))}
            </div>
          </div>
        </details>
      </SettingGroup>

      <figure className="about-closing-motto" aria-label={t('about.closingMotto')}>
        <blockquote className="about-closing-motto__quote">
          {t('about.closingMotto')}
        </blockquote>
      </figure>

      <div className="about-footer-copyright">
        <p>
          Copyright © 2026{' '}
          <a
            href="https://github.com/yuan278501381"
            target="_blank"
            rel="noopener noreferrer"
            className="about-footer-link"
            onClick={(e) => {
              e.preventDefault();
              void openExternalUrl('https://github.com/yuan278501381');
            }}
          >
            <strong>Yy1 (GitHub yuan278501381)</strong>
          </a>{' '}
          & Tools3000 Contributors.
        </p>
        <p className="about-footer-sub">
          Licensed under the{' '}
          <a
            href="https://github.com/yuan278501381/Tools3000/blob/main/LICENSE"
            target="_blank"
            rel="noopener noreferrer"
            className="about-footer-link"
            onClick={(e) => {
              e.preventDefault();
              void openExternalUrl('https://github.com/yuan278501381/Tools3000/blob/main/LICENSE');
            }}
          >
            <strong>GPL-3.0 License</strong>
          </a>
          . Designed with passion for extreme productivity.
        </p>
        <p className="about-footer-sub">
          Free code signing provided by{' '}
          <a
            href="https://signpath.io/"
            target="_blank"
            rel="noopener noreferrer"
            className="about-footer-link"
            onClick={(e) => {
              e.preventDefault();
              void openExternalUrl('https://signpath.io/');
            }}
          >
            <strong>SignPath.io</strong>
          </a>
          , certificate by{' '}
          <a
            href="https://signpath.org/"
            target="_blank"
            rel="noopener noreferrer"
            className="about-footer-link"
            onClick={(e) => {
              e.preventDefault();
              void openExternalUrl('https://signpath.org/');
            }}
          >
            <strong>SignPath Foundation</strong>
          </a>
          .
        </p>
      </div>
    </div>
  );
};
