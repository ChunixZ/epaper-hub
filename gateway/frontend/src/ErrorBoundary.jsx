import { Component } from "react";

export default class ErrorBoundary extends Component {
  constructor(props) {
    super(props);
    this.state = { error: null };
  }

  static getDerivedStateFromError(error) {
    return { error };
  }

  render() {
    if (this.state.error) {
      return (
        <section className="card" role="alert">
          <h3>页面渲染出现异常</h3>
          <p className="muted">{this.state.error?.message || "未知错误"}</p>
          <div className="btn-group">
            <button
              type="button"
              className="btn btn-primary"
              onClick={() => this.setState({ error: null })}
            >
              重试渲染
            </button>
            <button type="button" className="btn" onClick={() => location.reload()}>
              刷新页面
            </button>
          </div>
        </section>
      );
    }
    return this.props.children;
  }
}
