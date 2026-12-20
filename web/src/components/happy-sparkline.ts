import type { ChartInstance, SamplePoint } from '../types.ts';

export class HappySparkline extends HTMLElement {
  private canvas: HTMLCanvasElement | null = null;
  private chart: ChartInstance | null = null;
  private points: SamplePoint[] = [];
  private accent = '#38bdf8';

  connectedCallback(): void {
    this.classList.add('happy-sparkline-wrap');
    if (!this.canvas) {
      this.canvas = document.createElement('canvas');
      this.appendChild(this.canvas);
    }
    this.accent =
      getComputedStyle(document.documentElement).getPropertyValue('--happy-accent').trim() ||
      '#38bdf8';
    this.render();
  }

  disconnectedCallback(): void {
    this.destroyChart();
  }

  setSamples(points: SamplePoint[]): void {
    this.points = points;
    this.render();
  }

  private destroyChart(): void {
    if (this.chart) {
      this.chart.destroy();
      this.chart = null;
    }
  }

  private render(): void {
    if (!this.canvas) return;
    if (this.points.length < 2) {
      this.destroyChart();
      this.renderSvgFallback();
      return;
    }

    const ChartCtor = window.Chart;
    if (!ChartCtor) {
      this.renderSvgFallback();
      return;
    }

    // Remove fallback SVG if Chart.js is available
    const fallback = this.querySelector('svg');
    if (fallback) fallback.remove();
    this.canvas.style.display = 'block';

    const labels = this.points.map((p) => p.t);
    const values = this.points.map((p) => p.v);

    if (!this.chart) {
      this.chart = new ChartCtor(this.canvas, {
        type: 'line',
        data: {
          labels,
          datasets: [
            {
              data: values,
              borderColor: this.accent,
              backgroundColor: 'rgba(56, 189, 248, 0.14)',
              borderWidth: 2,
              fill: true,
              tension: 0.3,
              pointRadius: 0,
              pointHoverRadius: 3,
            },
          ],
        },
        options: {
          responsive: true,
          maintainAspectRatio: false,
          animation: false,
          events: [],
          plugins: {
            legend: { display: false },
            tooltip: { enabled: false },
          },
          scales: {
            x: { display: false },
            y: { display: false },
          },
        },
      });
    } else {
      this.chart.data.labels = labels;
      this.chart.data.datasets[0].data = values;
      this.chart.update('none');
    }
  }

  private renderSvgFallback(): void {
    if (!this.canvas) return;
    this.canvas.style.display = 'none';
    let svg = this.querySelector('svg');
    if (this.points.length === 0) {
      if (svg) svg.remove();
      return;
    }
    if (!svg) {
      svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
      svg.setAttribute('viewBox', '0 0 200 50');
      svg.setAttribute('preserveAspectRatio', 'none');
      svg.style.width = '100%';
      svg.style.height = '100%';
      this.appendChild(svg);
    }

    const vals = this.points.map((p) => p.v);
    const min = Math.min(...vals);
    const max = Math.max(...vals);
    const span = max - min || 1;
    const step = this.points.length > 1 ? 200 / (this.points.length - 1) : 200;
    const pts = this.points
      .map((p, i) => {
        const x = this.points.length === 1 ? 100 : i * step;
        const y = 44 - ((p.v - min) / span) * 38;
        return `${x.toFixed(1)},${y.toFixed(1)}`;
      })
      .join(' ');

    if (this.points.length === 1) {
      svg.innerHTML = `<line x1="0" y1="25" x2="200" y2="25" stroke="${this.accent}" stroke-width="1.5" stroke-dasharray="4 4" opacity="0.5"/>`;
    } else {
      svg.innerHTML = `<polyline fill="none" stroke="${this.accent}" stroke-width="2" points="${pts}"/>`;
    }
  }
}

customElements.define('happy-sparkline', HappySparkline);
